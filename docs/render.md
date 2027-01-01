# Render module

`quench_render` (stage 5 of the [Roadmap](roadmap.md)): a retained scene and the standard frame drawn from it. Public
headers in `include/quench/render/`, sources in `src/render/`, the shader library in `shaders/quench/`. Verified on
the Mac with Metal and with Vulkan through MoltenVK, and in the iOS Simulator; on the user's iPhones the stage 10
code ran the device tests and the demo's benchmarks (2026-11-06), the stage 11 effects and the stage 12 area lights
(the demo's tunnel) ran on the iPhone 17 only, measured and captured, not looked at on its screen
([Performance](performance.md#the-tunnel-on-the-iphone)). The engine demo (`examples/demo`, [Engine demo](demo.md))
shows every part of it.

The code comes from TrailForge (`b97883e`: `src/render/Renderer.*`, `shaders/scene.hlsl`, `TimeOfDay.*`), generalized:
no terrain, vehicles, trees or other game layers, and no fixed material enum. Where TrailForge and Ashfall (`2d5db57`,
`shaders/scene.hlsl`) had identical shader functions, the comment says so.

## Using it

```cpp
#include <quench/render/MeshBuilder.h>
#include <quench/render/Renderer.h>

using namespace quench;

auto renderer = render::Renderer::create(device);          // Result<Renderer>; the engine pipelines are created here
render::Scene scene(device);                                // meshes, textures, materials, instances, lights
const render::MeshData sphere = render::sphereMesh(0.5f);
const render::MeshId mesh = *scene.addMesh(sphere.desc("sphere"));
const render::MaterialId red = scene.addMaterial({.baseColor = {0.8f, 0.1f, 0.1f, 1.0f}, .roughness = 0.3f});
const render::InstanceId ball = scene.addInstance({.mesh = mesh, .material = red, .transform = model});
const render::Daylight day = render::daylightFor(towardSun);
scene.addLight({.type = render::LightType::Directional, .color = day.sunColor, .direction = -towardSun});
scene.setEnvironment(day.environment);

// Every frame (Game::render): move what moved, then draw into the frame's target.
scene.setTransform(ball, model);
renderer->render(scene, {.view = camera, .fovY = fov, .nearPlane = 0.1f, .time = t}, frame.commands, frame.target);
```

- **Handles** (`MeshId`, `TextureId`, `MaterialId`, `InstanceId`, `LightId`, `SurfaceId`, `PassId`) are plain values
  with a generation: a removed handle stays invalid when its slot is reused (`contains()` tells). Using a stale or
  null handle is a programming error (`QUENCH_ASSERT`; ignored in release builds).
- **Meshes** use the engine vertex (`render::Vertex`, 64 bytes: position, normal, uv, linear color, tangent) and
  32-bit indices, counter-clockwise front faces. The tangent is glTF's (xyz along +u, w the sign of the bitangent
  `w * cross(normal, tangent)`, which points toward -v): MikkTSpace's frame, the one normal map bakers use.
  `MeshBuilder.h` makes boxes, planes, spheres and tori with their tangents, and `computeTangents` gives any other
  procedural mesh MikkTSpace tangents (it may split vertices on mirrored uv seams). Bounds for culling are computed
  on upload.
- **Textures** are RGBA8 (`TextureData`, sRGB or linear), mipmaps generated on the GPU. Loading files is stage 6.
- **Materials** replace the games' fixed material enums: base color, emissive, roughness, metallic, alpha cutoff,
  blend mode (opaque, alpha blend, additive), double-sided, shadow mode, four textures and four `vec4` parameters
  for custom surfaces. The standard surface reads texture 0 as base color (sRGB), 1 as glTF's metallic-roughness,
  2 as a tangent-space normal map (linear, glTF's convention: +y toward -v) and 3 as emissive (sRGB, multiplied with
  the material's emissive). The shadow mode (`ShadowMode`) is `Auto` by default: opaque materials cast solid shadows,
  alpha-blended ones translucent shadows, additive ones (light) none; `None`, `Solid` and `Translucent` override it.
  The alpha cutoff cuts the shadow too.
- **Instances** carry a transform, a color, a `vec4` for the surface shader, visibility and shadow casting. The color
  and the vector can change later (`Scene::setInstanceColor`, `SceneAssets::setInstanceColor` for the parts of a placed
  model). The previous transform is kept for motion vectors; `setTransform(..., teleport = true)` drops it (a respawn).
  `InstanceDesc::castsShadows` can change later (`Scene::setCastsShadows`, and `SceneAssets::setCastsShadows` for
  the parts of a placed model, since 2026-11-10): an instance that casts none is in no shadow map, among no traced
  shadow or occlusion rays' geometry and no rain occluder. A shell around another instance (an inverted-hull
  outline) has to be one: as a caster it shadows what it surrounds wherever the shadow maps resolve the gap
  between them (test `renderer_instance_without_shadows`: a box inside a shell 5 cm larger gets 0.000 of the
  sun's light while the shell casts, 1.000 when it does not, with shadow maps and with traced shadows).
  `InstanceDesc::rayTraced = false`, chosen when the instance is added, keeps it from the rays and their memory
  ([below](#ray-traced-shadows-and-ambient-occlusion)).
- **Lights**: the first directional light is the sun (cascaded shadows, the sun disc in the sky). Further directional,
  point, spot and area lights (rect, disk, tube; [Area lights](#area-lights)) light surfaces without shadows; per
  frame the 16 nearest to the camera are used, at most 8 of them area lights. A light with zero color or intensity
  is off.
- **Environment**: sky colors, atmosphere model or gradient, sun disc, ambient, height fog, exposure.
  `render::daylightFor(towardSun)` gives a sun color and an environment for any sun elevation (night, twilight,
  sunrise, day: TrailForge's time-of-day palette).
- **Units**: meters, linear HDR. A directional light's `color * intensity` is the irradiance on a surface facing it;
  a point or spot light's is the irradiance at 1 m (inverse square with a smooth window to zero at `range`); an area
  light's is the radiance of its surface, the value an emissive material of the same look would have.

The scene is retained so that later backends can build from it (ray tracing: acceleration structures from the meshes
and instances, stage 9). One `render()` per scene and frame: motion vectors are measured from the scene's previous
render, and switching cameras or scenes needs `View::cut`. A cut (also one the renderer makes itself: a new size, a
camera that jumped more than 6 m or turned more than about 25 degrees) restarts the TAA and upscaler jitter, the
shaders' per-frame noise and the probe rays' rotation, so a frame depends only on the frames since the last cut, not
on how many were rendered before it (in a scripted run, the frames spent waiting for loads in real time).

## Simulation LOD

The renderer culls draws. A game can separately schedule cosmetic work with
[`quench::SimulationView` and `SimulationClock`](../include/quench/SimulationLod.h). Construct the
view once from the final rigid camera matrix, vertical field of view in radians and frame aspect.
A default view keeps everything active. A positive angle widens each side of the frustum, and
the near range protects objects close to the eye in every direction.

```cpp
// Keep one clock per decoration, across frames.
quench::SimulationView visible(cameraView, fovY, aspect, 0.18f, 18.f);
bool active = visible.relevant(center, radius, shadowOffset);
if (decoration.clock.due(simulationSeconds, active, 6.0))
    decoration.sample(simulationSeconds);
```

The optional world-space offset tests the sweep from the sphere to its translated position.
Include any additional views, reflections and interactions in the active decision before calling
`due`. This is a conservative frustum test with no occlusion or depth readback. The first call,
a backwards clock and re-entry request a sample immediately. Offscreen, zero Hz holds the last
sample and positive rates limit sampling. Sample at the current absolute time. Keep authoritative
motion, collisions, and gameplay on their fixed tick, independent of the camera.

See [animation](animation.md#animation-lod), [particles](particles.md#spawning) and
[the Water demo](water.md) for uses and limits.

## Streaming procedural meshes

Use `render::MeshStream` from `quench/render/MeshStream.h` for rigid geometry that can be
rebuilt from a small recipe. A scene and the application's job system must outlive the stream.
Keep a coarse mesh available while the finer level loads. For cooked models see
[SceneAssets](assets.md).

```cpp
// Once, at scene creation. Register one recipe per shared shape and detail level.
render::MeshStream stream(scene, app.jobs(), {.preload = 5, .keep = 12});
auto shape = stream.add([radius] {
    std::vector<render::MeshStream::Part> parts;
    parts.push_back({render::sphereMesh(radius)});
    return parts;
});

// Each frame before drawing, request the shape for every placement that might use it.
stream.request(shape, distance - switchDistance);
stream.update();
auto meshes = stream.meshes(shape);
```

The smallest signed distance in metres wins. Subtract a bounded travel allowance for a fast
camera. The stream schedules the closest requests first, limits pending groups and uploads
complete groups within `uploadBytes` per frame. A single oversized group can progress. A group
can contain a stem and a crown with different permanent shadow proxies. Keep builders
self-contained and safe on workers, even after the stream is destroyed. Without workers, pump
`JobSystem::runFor` as the app's asset manager does.

An empty span means use the fallback. Once the group is ready, create the instances at the
chosen detail. Remove them when switching away. Even invisible instances hold a mesh reference.
After all users leave the keep range and release their instances, the next update can free the
group. Outstanding jobs that finish outside the preload range drop their results. Remove instances
before destroying the stream or the scene retains the referenced group. Treat the returned span as
borrowed until the next update. Set `MeshStream::Settings::residentBytes` for a hard limit on the
published vertex, index and packed tree payload reported in `stats().bytes`. Zero leaves this unlimited.
Under pressure, farther unused groups can leave before the keep boundary. Referenced groups stay
pinned. Completed jobs that cannot yet fit count toward `maxPending` and `stats().deferred`.
A single group larger than the cap fails. Worker scratch, fallback meshes, allocator padding and
in-flight resources require additional memory.

### Spatial detail pages

`MeshStream::bakePages(mesh, 4096)` partitions a rigid triangle list offline. Save each nonempty
`Page::detail` as a separate .qmodel file and retain its fallback, centre, radius and error in the
level. Release the input and encoded blobs after cooking. A page with no reduction stays entirely
in its fallback. Each detail page has local vertex indices and locked borders on the proxy.
Keep the same material and transform across the swap.

Register a path with `stream.addPage(path)` once per detail file. Multiple placements can use
the same stream ID. On a rigid fallback call `stream.bindCluster(instance, page, false, id)`.
This copies the subtree bounds and error and associates the placement with the automatic request
for that ID. Do not retain the encoded payload. Keep the fallback mesh resident.

Call `stream.update()` once per frame. Check `stream.clusterWanted(instance)` and
`!stream.meshes(id).empty()` before switching to detail. On a change of state call
`stream.setClusterMesh(instance, mesh, detailed)` with the child or fallback mesh. This keeps
the placement slot stable and updates the scene's mesh references. A detailed instance pins
its mesh until replaced. Remove all instances before destroying the stream.

For a three-level hierarchy call `MeshStream::bakeBranch(page)` on each nonempty detail page.
Store `Branch::payload` in place of its original detail. A terminal branch has no children and
uses the normal one-file swap. A split stores two child proxies together in the payload and two
full-resolution `Page::detail` files separately. Preserve the order, centres, radii and errors
of both children. Discard their temporary meshes after cooking. The baker keeps the simpler path
for small pages, non-decreasing error or insufficient triangle savings.

Register a split with `auto id = stream.addPage(path, 2)`. Bind its resident fallback as above.
Build a stable pair of `MeshStream::Child` records with just the bounds and the IDs from
`stream.addPage(childPath)`. After each update call `stream.updateBranch(instance, id, children)`
for each split placement in place of the manual mesh swap. This installs the complete pair
atomically, then lets the same renderer select each child independently on subsequent frames.
The parent stays available for collapse. Hiding or removing the parent also hides or removes
its children. Use the same child IDs for the lifetime of the binding.

Positions and tangent handedness stay exact. Directions use steps of 1/4096, UVs retain 16
mantissa bits and colours retain 10 before the usual meshoptimizer encoding. Decoding yields
ordinary full-size CPU vertices. Budget the uploaded meshes, their cluster data and the intermediate
proxies. `Stats::sourceBytes` accumulates encoded bytes for successfully published loads only,
including reloads. It excludes abandoned jobs. `splits` and `refinements` count placement
transitions, not unique files or active instances.

For smaller resident vertex buffers use `Scene scene(device, true)` and check
`Scene::compactVertices()`. The opt-in is available with native Metal indexed command lists.
It covers rigid meshes uploaded directly, the rigid parts of SceneAssets models (packed on the loading job)
and the prepared cluster trees in MeshStream. Positions and UVs keep their float precision. Normal and tangent components
use signed normalized 16-bit values and linear colours use half floats. This uses 44 bytes
per vertex instead of 64. Meshes with out-of-range data or deformation keep the original
layout. Leave the option off for custom shaders that require full precision in those attributes.
The stream accounts for the chosen GPU stride. CPU staging and graphics pipelines are outside
both the detail budget and the cluster workspace. Ray hits decode the same attributes as raster.
A custom surface that never uses an alpha cutoff can define `QUENCH_SOLID_SURFACE` before
including `SurfaceEntries.hlsli` to omit the discard in its colour pass.

Native indexed lists can select pages on the GPU with `gpuDrivenClusters`, `gpuClusterLod`,
`clusterCulling`, positive `clusterLodErrorPixels` and `gpuPageRequests` (on by default).
The kernel checks projected error, the camera frustum and authored occluders. With
`clusterLodHiZ` it also uses the current opaque depth pyramid when available. This applies
even if the drawing pass used previous-frame depth. When adaptive Hi-Z skips the pyramid,
page requests still run on the GPU without the depth test.

The GPU reduces the priority of each shared page to the largest visible pixel error and
returns a placement bit mask. Detailed placements use a 90% exit threshold. Three asynchronous
download slots let the renderer poll for the newest completed result without waiting. Jobs and
uploads stay on the CPU. A branch swap can reuse a completed mask for unchanged placements.
Instance generations and demand versions reject stale bits. Expect a delay of several frames after a camera cut. The scene keeps
drawing the last selection or a proxy while waiting. The workspace cap includes root storage,
staging, requests and all three downloads. Track `clusterPagesGpu`, `clusterPagesHiZ`,
`clusterPagesRead`, `clusterPageFeedbackBytes` and, on read frames, `clusterPageRequests` and
`clusterPagesHidden`. The latter counts rejected placements, before sharing.

With `residentBytes` every page of a full pool can still be wanted. When a page waits whose pixel error is at
least twice that of others, enough of the least needed automatic pages yield: `clusterWanted` turns false for their
placements. Follow it as usual. They go back to the fallback and the next update releases them. Pages of a similar
need do not take turns, and none yields when that would not make enough room.

Portable paths, disabled GPU selection or insufficient workspace use CPU selection.
Zero tolerance requests full visible detail subject to the pool cap. To submit placement
requests manually, omit the ID from `bindCluster` and call `stream.requestCluster(id, instance)`
before `update()`. Only automatic bindings let the GPU merge shared IDs.

For manual distance-based prefetch use `stream.requestPage(id, page, localEye, pixels, tolerance)`.
For a uniform scale transform the camera into object space, use half the render height divided by
tan(vertical FOV / 2) for pixels, and a positive tolerance in pixels. Preload and keep are in local
units on that path.

## Draw order

Cut-outs cannot be sorted out before their shader ran: every one of the overlapping leaves of a crown is shaded,
unless something in front is in the depth already. So the renderer draws the solids first, then what a vertex shader
moves, then the cut-outs (`alphaCutoff > 0`). Leaves behind hills and houses then fail the depth test. The price is
the ground under leaves, which is now shaded before they cover it. Looking down on trees over an expensive ground
shader can cost a few percent more than the reverse. Set `alphaCutoff` only on materials that need it.

Cut-outs are drawn from the near to the far in bands of distance, across surfaces, materials and meshes. Each band
reaches half as far again as the one before. Otherwise the near crowns of one kind of tree would be shaded over the
far ones of every kind drawn earlier. The price is more draws: instances of one mesh join in one draw only inside a
band.

From a million triangles of plants and cut-outs in view they also get a pass of their own
(`RenderStats::plantPass`). A tile-based GPU starts to shade a pass when all of its triangles are binned. With two
passes it bins the plants while it shades the solids. The image and the depth are stored and loaded once more.

The nearest surface shows whatever the order. Of two at exactly the same depth the later one shows. On an M4 Pro the
screen derivatives at the edges of triangles, and with them the texture level, also depend a little on what else is
drawn, so a few pixels there can come out some levels different.

## Reducing raster work

Only sun caster culling is on by default among these `RenderSettings` options. In the Water demo, open
**Rendering optimizations** to compare terrain culling, tree shadows, static depth and wind. Measure in the
intended view. Extra draws, buffer traffic and CPU tests can cost more than the work they save.

- **Walls.** Pass world-space `Occluder` panels to `Scene::setOccluders` and enable `occlusionCulling`.
  Each panel spans its centre plus or minus its two half axes. Keep it inside an opaque surface, split
  around openings and replace the list when walls move or disappear. The camera tests bounds against the
  16 panels that look largest, one by one, and against all panels together: they are drawn on the CPU into
  a small depth map (512 x 288), so a row of houses hides what no single wall does. A gap narrower than
  about 4 pixels of a 1080p image can be missed there.
  Casters and ray geometry remain in the scene. `RenderStats::occluded` counts whole instances skipped.
  A surface with a vertex function is drawn away from its mesh, so its instances are always drawn. Set
  `occlusionPadding` to the farthest it moves a vertex (metres) to cull them too: the palms behind a town.
- **Depth from the prepass.** Traced and screen-space effects need a depth prepass. When it draws what the main
  pass draws, to the pixel, the main pass starts from its depth and shades only what is seen
  (`RenderStats::depthReused`). This pays under trees, where most leaves are hidden by others. Every opaque
  surface in the prepass has to be the standard one or bring its `surface_gbuffer_fs`
  (`SurfaceDesc::gbufferShader`). A prepass that ends at `indirectRange` or `reflectionRange` works too: what lies
  farther is drawn as before. Native lists with temporal Hi-Z and the cluster visibility buffer keep their own depth.
  Where that prepass holds every opaque surface and the device has no native lists, the main pass draws without
  writing depth: a GPU tests the depth before it shades a cut-out only when the cut-out writes none. In a wood on an
  NVIDIA L4 with Direct3D 12 that took the main pass from 9.8 to 3.3 ms
  ([Performance](performance.md#ray-tracing-on-windows)).
  A prepass is not added for this alone: over the whole view, measured from the air, from the shore and in a wood, it
  cost about as much as it saved.
- **The rays' data on the GPU.** Ray tracing holds a second copy of every mesh it can hit, the acceleration
  structures and the hit textures: hundreds of MiB in a large scene (`RenderStats::rayMemoryBytes`, also in frames
  without rays). When no frame has wanted rays for `RenderSettings::rayHoldFrames` (default 600), all of it is freed.
  The next frame that traces builds everything at once, which shows as a hitch, so set 0 (keep) in a game whose views
  switch the rays off and on by themselves. A frame with `raysIdle` counts as one that wants rays. The bottom levels
  belong to the scene and go only when no renderer that draws the scene traces it. The copies of the meshes grow in
  steps of 16 MiB (64 MiB on SDL GPU) with up to an eighth to spare. They do not shrink while rays are in use.
- **The textures of ray hits.** A hit cannot bind the textures of its material, so the renderer keeps copies of 256 x
  256 texels with their mip levels in two arrays: base colors and glow, and roughness, metal and relief. The game says
  how many each may hold, `RenderSettings::rayHitTextures` (default 64, at most 2048, 0.33 MiB each). The arrays grow
  by doubling with what the scene uses, so a high number costs nothing in a small scene. Beyond it the masks of
  cut-outs come first, then the textures of what is largest from the eye, and the other hits have their material's
  plain values. `RenderStats::hitColorTexturesWanted` and `hitDataTexturesWanted` say what a scene asks for: take the
  number from them. Set it when a scene is loaded, since a smaller one makes the array again in one longer frame.
- **A range for the rays.** Set both `indirectRange` and `reflectionRange` and the prepass draws only what lies
  within the longer one, the tracing passes cover only that part of the screen, and a frame without a surface in
  reach traces nothing (`RenderStats::raysIdle`): a map seen from high above pays for no ray. Beyond the reach of its
  readers, and deeper than 0.6 m under an open sea, the prepass writes the mesh's normal and does not run the surface
  function. A function that discards by itself names a call that does just that before including
  `SurfaceEntries.hlsli`:

  ```hlsl
  #define QUENCH_SURFACE_CUT(i) leafCut(i) // i: QuenchSurfaceInput; discards where the surface function does
  ```

- **Motion nobody sees.** A rigid instance whose own motion since the last frame is under 1/64 pixel is not drawn
  into the motion vectors: a yacht at anchor a kilometre away.
- **Resident cluster LOD (experimental).** Set `MeshDesc::clusterLod` for procedural meshes, or list exact
  asset paths in `SceneAssetsSettings::clusterLodModels` for cooked models. To prepare all eligible
  parts on the decoder, set `SceneAssetsSettings::clusterAllRigidModels` before loading. Start with
  `RenderSettings::clusterLodErrorPixels = 1.5f`. Zero restores the full resident mesh. Keep the model LOD fixed
  for comparisons. For this path leave `clusterTriangles` at zero.
  - During upload preparation (on the decode worker for models), Quench sorts triangles spatially into a
    binary tree. A leaf holds 128 triangles. Above 65,536 triangles the leaves double with the source, so that no
    tree has more than 512 of them. Native trees with over 64 leaves use a shared workgroup frontier. Rejected
    branches stop before their children. Each interior approximation uses the original vertices,
    accounts for normals and locks open edges. The full-detail prefix contains the same triangles in leaf
    order. Avoid geometry that relies on coplanar draw order. Additional indices are capped at the original
    index count. The tree and all approximations stay resident.
  - The selector compares estimated object-space error with a pixel budget using the instance stretch, nearest
    sphere depth, vertical field of view and internal render height. It refines near the camera or where a
    reduction failed. With `clusterCulling` it can skip hidden branches. Camera depth and opaque colour
    use the same selection. Skinning, morphs, compute deformation, custom shadow vertices, cutouts, alpha
    blending and meshes of 512 triangles or fewer use their ordinary path. Shadow maps and ray structures
    keep their original detail policy.
  - Inspect `clusterLodInput`, `clusterLodCulled` and `clusterLodDrawn` once per camera frame.
    Subtract the last two from the first to measure simplification alone. `clusterLodProxies` counts
    accepted interior nodes and `clusterLodDraws` counts CPU ranges plus GPU submissions. Watch frame time and calls,
    since each instance can select different ranges. The error is an estimate: an area-weighted mean distance with
    a share for the normals, not a bound. On rocks and reefs the largest deviation measured was 1 to 2 times the
    stored error. Separate small parts (a screw, an edge strip) can vanish whole and count little. Texture
    coordinates, colours and tangents are not in it.
  - Adjacent instances with the same pipeline, mesh, material and identical visible index ranges stay
    instanced. The CPU compares the cuts for repeated instances. `clusterLodShared` counts the extra
    copies sharing those ranges. The CPU path submits one draw per contiguous range in each run.
  - For native Metal on Apple family 7 or later, set both `gpuClusterLod` and `gpuDrivenClusters`.
    The CPU collects visible objects and groups them by compatible pipeline, material and mesh.
    The GPU selects a cut per rigid instance, compares adjacent cuts, scans scratch sizes in stable
    order and packs indexed draws. Each batch executes one range of a Metal indirect command buffer.
    The native shader variant reads its sampled resources through a fragment argument buffer.
    Other backends use the portable path below. Missing ICB support for a pipeline uses the standard
    indexed indirect arguments. Limits per view are 65,535 instances, 8,388,608 leaf spans and a
    128 MiB source arena. Exceeding these limits selects the portable path for the view.
  - With native lists, `clusterCulling` and `clusterLodHiZ`, a second visibility pass samples this
    frame's opaque depth. The renderer reuses screen-space or ray-effect depth when available and
    draws a dedicated depth pass otherwise. Reversed-Z levels store the minimum over each 2×2 block,
    including clear pixels. Projection uses the jittered camera. Bounds crossing the near plane or a
    viewport edge stay visible. A rigid mesh without a tree is tested as one leaf. Animated geometry
    and custom vertex deformation can contribute depth while keeping their own draw path. Transparent
    objects, shadows and ray structures keep their existing paths. No authored walls are required.
  - Enable `clusterLodTemporalHiZ` to skip the dedicated depth prepass. On native lists,
    the renderer reduces the opaque target before water, transparent objects, cutouts, skinning and
    custom vertex deformation. The latter three opaque categories render once after the capture.
    Existing ray and screen-space prepasses and custom opaque passes keep current-frame visibility.
    `clusterDepthTemporal` reports the history path. `clusterDepthReused` reports actual reuse.
    The first frame, camera cuts, interrupted history and changes of scene, projection or size start with
    frustum and authored-wall tests alone. The shader projects current bounds into the last jittered camera with a
    margin of one pixel for the jitter. For a still eye a 32 by 16 mask invalidates the old projected
    bounds of moved or removed rigid casters. When the eye moved, or movers cover the whole mask, the old depth
    only predicts what is visible: after the opaque pass the ranges it rejected are tested once more against the
    depth of this frame, and those that show are drawn in a pass of their own after the plants and cut-outs.
    Nothing visible is missing in any frame, at any speed of the eye. That pass costs time: see
    `clusterLodAdaptiveHiZ`.
  - Native lists keep a GPU arena for mesh trees and source indices, keyed by scene and
    generational mesh handles. Vertex buffers stay with the original meshes. The immutable
    prefix grows as meshes enter view. Pin the visible set, recycle cold ranges on pressure and
    rebuild fragmented prefixes when necessary. Switch to portable rendering if it does not fit. Scene changes and leaving
    native cluster rendering invalidate the arena. `clusterResidentBytes` reports the occupied
    prefix (including retired slots), `clusterGeometryUploadBytes` counts newly inserted data.
    These counters exclude vertex buffers, scratch and internal relocation on growth.
  - The native baseline uses a stable frustum with a one-pixel TAA margin. Matching jobs,
    camera, clipping planes and scratch budget reuse the packed ranges and indirect arguments
    (`clusterCutReused`). Even after movement the GPU skips writes where the job layout,
    leaf spans and destination still match. Depth refinement uses separate arguments and
    appends scratch, keeping the baseline available. With a cached baseline there are zero
    selection dispatches without depth and four with depth. A cold baseline costs four more, and so does the
    second look after a frame that began with old depth.
  - `clusterLodAdaptiveHiZ` optionally samples temporal visibility. One asynchronous readback
    of the final counts and saved baseline metadata uses 28 bytes per command, 48 with a second look. Polling its
    completion fence avoids a CPU wait. `clusterDepthSavings` is the fraction of list triangles
    removed after accounting for overflow and instancing, or -1 before the first result.
    Below 4% the renderer pauses depth capture and refinement for 180 frames
    (`clusterDepthBypassed`). A new sample must reach 6% to keep it enabled after a pause.
    While the eye moves the limits are 50% and 60%, because of the second look: with 50 houses in view on an
    M4 Pro, hiding 40% of the triangles still made the frame 5% longer than LOD alone, hiding 78% made it 12% shorter.
    Active views resample after 60 frames. Cuts, scene and projection changes reset the trial at once. Moving over
    three metres or turning past a forward-vector dot product of 0.96 resets it 60 frames after its start
    or its answer at the earliest, so that a fast flight is not on trial in every frame.
    These are heuristics for geometry savings. Measure actual frame time for the target hardware.
    Enable this option with `clusterLodTemporalHiZ` unless most of the scene is hidden most of the time.
  - Set `clusterWorkspaceBytes` to cap the aggregate LOD workspace (zero selects 96 MiB).
    Stats report `clusterWorkspaceBytes`, `clusterWorkspaceLimit`, `clusterMemoryLimited` and
    `clusterPageEvictions`. The limit includes live index arenas, staging, jobs, ranges, draw
    arguments, the adaptive probe, ID target and depth pyramid. It excludes original meshes,
    CPU-side caches, driver command pools, cycling, transient copies and resources awaiting GPU completion.
    Native Metal shares completed indirect command buffers across submissions. Its idle cache
    holds at most six lists and 64 MiB total, outside this workspace. Active lists remain exclusive
    to their commands until the GPU completes them.
    Shorten scratch first, then fall back to portable selection or CPU cuts. A smaller cap can
    increase triangle work. Measure process footprint separately.
  - Experimental `clusterVisibilityBuffer` replaces native Hi-Z with an R32F instance ID pass
    for standard rigid opaque meshes. The GPU marks the frontmost owners and drops fully hidden runs
    before material shading. A surviving run keeps its instances and rasterizes again with the saved
    depth. Custom surfaces and cutouts retain ordinary draws. This costs four bytes per internal pixel
    plus a second argument buffer and three compute passes. It is off by default.
  - Native lists reserve up to twice the portable automatic scratch budget (128 MiB maximum)
    with depth refinement, otherwise one cut. An explicit `clusterLodBudgetBytes` applies to both passes
    together. Overflow uses the source mesh for the initial cut and the saved first cut for refinement.
    `clusterLodCommands` counts slots including empty records. `clusterLodLists` counts native colour
    executions. `clusterDepthLevels` and `clusterDepthDraws` count pyramid levels and dedicated draws.
    `clusterLodDispatches` counts four selection and packing dispatches per cut, excluding reduction and
    ICB encoding. CPU audit counters exclude scene depth. For a diagnostic outside a timed region, call
    `Renderer::downloadListTriangles()` after submission. This waits for the GPU and counts the triangles
    drawn from the native lists of the frame, including ordinary rigid geometry and multiplying each draw by its
    instance count.
  - The portable `gpuClusterLod` path uses one camera compute dispatch across eligible meshes. Each workgroup traverses
    one independent hierarchy or compacts a set of matched ranges. A prefix scan keeps spatial order.
    One indexed indirect draw per run is reused for camera depth and colour. The renderer copies each
    participating tree and source index buffer once into a frame arena. Shadow and ray structures
    keep the source mesh. `clusterLodDispatches` reports the number of camera LOD dispatches.
  - `clusterLodBudgetBytes` limits compact output indices. Zero budgets 36 bytes per internal pixel,
    clamped to 4–128 MiB. A positive override can go lower. Matched runs reserve only the selected
    indices once. Independent jobs reserve the source index count as an upper bound. Inspect
    `clusterLodReservedBytes` and `clusterLodBudgetBytes` in the frame stats. The input arena (up to
    128 MiB), job and indirect buffers and backend cycling are additional. Work beyond the limits and
    devices without compute or indirect draws use CPU ranges.
  - `clusterLodGpuInput` counts triangles in all instances submitted for GPU compaction. Its subset
    `clusterLodSharedInput` uses CPU-matched spans. `clusterLodGpuDraws` is part of `clusterLodDraws`.
    Enable `clusterLodAudit` to include GPU jobs in the CPU estimates of input, culls, output and proxies.
    Disable auditing for timings.
  - On the portable path with `clusterCulling` and `occlusionCulling`, `clusterLodHiZ` combines the current frame's
    `Scene::setOccluders` walls in a 64 × 64 linear-depth pyramid. Only fully covered cells contribute.
    The CPU builds the levels. CPU and GPU selectors both test cluster bounds against them. The
    pyramid has no history and requires explicitly provided solid occluders. `clusterLodHiZCulled`
    counts additional source triangles rejected after frustum and individual wall tests (audit GPU jobs).
  - `MeshStream::Part::clusterLod` prepares procedural hierarchies on the build worker. The upload
    budget covers proxy indices and packed nodes. Keep a small fallback mesh ready while streaming
    whole groups. Individual nodes within a group remain resident together.
- **Triangle groups.** Set `MeshDesc::clusterTriangles` before upload for large, spatially ordered rigid meshes
  (try 512 for terrain). With `clusterCulling`, the CPU joins neighbouring visible groups into index ranges.
  It tests the opaque camera pass against the frustum and any walls, and plain depth casters against each
  sun cascade. Multi-instance batches stay intact. Keep vertices within the supplied mesh bounds.
  `gpuClusterCulling` prefers compute and indexed indirect draws for frustum and cascade tests where
  supported. Walls then cull whole instances only. CPU ranges remain the fallback.
  `clusterTrianglesCulled` counts CPU skips across passes. `gpuClusters` counts groups dispatched.
  There is no GPU readback, so `shadowTriangles` is an upper bound for indirect draws.
- **Sun caster culling.** `shadowCasterCulling` defaults to true. Rigid meshes in scenes with
  standard materials benefit automatically. A custom surface in use can sample a shadow anywhere,
  including one cast by an ordinary mesh. Without an explicit allowance, the renderer therefore
  skips this optimisation for the whole scene when custom materials are in use. In standard scenes
  it leaves skinned and morphing casters alone unless you supply that allowance.
  The renderer follows each bounding sphere away from the sun and tests which camera slices its
  shadow can reach. This keeps offscreen shadows and skips unused draws in the depth and transmittance
  maps. Normal bias and filter taps have an automatic allowance. Add the maximum displacement beyond
  the mesh bounds and any custom shadow lookup offset in world metres. Assign that sum to
  `shadowCasterPadding` for the whole scene. Zero explicitly promises no extra displacement.
  Set `shadowCasterCulling = false` for unbounded lookups or to measure a baseline. Compare `shadowTriangles`
  and captures with the same camera cut, time and frame count. Local light maps and rays are unchanged.
  Triangle groups are tested the same way one by one. Seen from above an open sea a shadow ends 12 m under its level.
- **Small casters.** `shadowCasterMinSize` (default 0: off) keeps casters whose radius is a smaller share of their
  distance from the eye out of the cascades beyond the first. 0.004 leaves out what is under ten pixels wide at 1080p.
- **Shadow detail.** Use `Scene::setShadowMesh(mesh, proxy, texelSize)` with a smaller, aligned mesh
  inside the original bounds. `shadowLod` permits this substitute in opaque sun depth passes when one
  shadow texel spans at least `texelSize` mesh units. The first cascade and cascades starting before
  `shadowLodMinDepth` metres retain the full mesh. Removing the proxy restores the original. Check
  `shadowProxies` and look for changes in distant shadows. Camera geometry stays the same.
- **Static depth.** `cacheStaticShadows` allocates an extra depth map per repeating sun cascade.
  The scene, light projection, rigid caster meshes and transforms must match. The renderer copies the
  saved depth and draws moving, cut-out and animated casters over it. Watch `cachedShadowInstances`
  while moving the camera or sun. When few frames reuse a map, leave this off.
  Changing render scale keeps the sun and transmittance textures when shadow resolution and
  cascade count stay the same. Cached depth still requires a matching projection and casters.
- **Shared vertex animation.** For a surface using `QUENCH_SURFACE_VERTEX`, compile
  `surface_deform_cs:compute` alongside `surface_vs` and `surface_shadow_vs`. Register the compute
  entry in `SurfaceDesc::deformShader`, set `MeshDesc::computeDeformation` before upload and give
  `surfaceVertexBudget` a nonzero vertex count (64 bytes each, capped at 2,097,152). Use a pass-independent
  function of the input vertex, instance and frame data such as wind and time. Instances used in multiple
  opaque or sun passes get priority. This may split instanced draws. Unselected instances and devices
  without compute use the vertex shader. `sharedSurfaceVertices` reports actual use.

## The frame

`Renderer::render` records, in this order:

0. **Ray tracing**, where a traced effect runs (below): the acceleration structures, a prepass of the opaque
   surfaces (depth; with reflections, indirect light or the denoising upscaler also a G-buffer of normal, roughness,
   albedo and metallic), the motion vectors when the temporal denoiser needs them, then full-screen passes that
   trace the sun's and the local lights' shadows and the ambient occlusion, update the probe grid, trace the
   reflections (also of the panes, "Clear coat" below) and the indirect light or the screen's probes, each followed
   by its filter. With ray-traced sun shadows the cascades of step
   1 are not drawn. The path tracer replaces steps 0 to 3 (below). Then screen-space ambient occlusion (GTAO,
   below) and screen-space reflections (SSR, below) where they run, after a prepass of their own when nothing is
   traced (with SSR also the G-buffer); after the HDR pass SSR copies the image for the next frame. Then, with a
   weather on the scene and `clouds` on, the clouds' passes (below): the weather map, the cloud shadow map, the
   volumetric march and its accumulation, the sky cube's faces; with `rain` or `snow` on, the rain occlusion map and
   the weather maps' rain regions (below).
1. **Shadow cascades** of the sun (standard depth, `Depth32Float` texture array): the view is split between linear and
   logarithmic distances up to `shadowDistance`, each cascade snapped to its texels; casters are culled per cascade.
   Solid casters write depth with their position only; cut-out ones run their surface and discard where it is cut
   out. Game `Shadow` passes run in each cascade after the scene's casters. A cascade with translucent casters then
   gets a second pass into its transmittance map (below).
2. **HDR pass** (`Rgba16Float`, reversed depth: near 1, far 0, infinite far plane): opaque surfaces, solids first,
   then those with a `shadowVertexShader` (plants in the wind), cut-outs last, each group sorted by pipeline and
   material, the cut-outs by distance first ("Draw order" below), then game `Opaque` passes, then the sky (atmosphere or gradient, sun disc, fog toward the
   horizon; with clouds, the sky with the clouds over it), then, with water on the scene, the water's surface
   ([Water](water.md#in-the-frame): the pass is cut for copies of the image and the depth, which the surface shows
   bent and dimmed behind it; its waves were evaluated into their textures before the pass), then the blended materials
   that lie on a surface (`MaterialDesc::onSurface`), then, where they stand in front of the scene, the clouds over all
   of that (the pass is cut again), then the other alpha-blended and additive surfaces back to front, each thinned by the
   clouds in front of it, then game `Transparent` passes.
   With rain or snow and clouds, the shafts of rain and snow and the rainbow over the HDR image.
3. **Motion vectors and TAA**: camera motion from the depth, moved instances drawn again into an `Rg16Float` target
   (cut-out ones only where the depth is their own, so their holes keep what is behind them). Where the rays drew
   them early, from the solids alone, what has come in front since (the water) gets its own camera motion here:
   without that a sea took the motion of its bed and smeared under a moving camera.
   TAA with a Halton (2, 3) jitter over 8 frames, the history clipped to the variance box of the 3 x 3 neighbourhood
   (YCoCg), then sharpening. Stationary silhouettes use a wider box and a longer history to keep fine lines
   steady as their pixel coverage changes. The resolve uses depth samples already read for motion and reads a
   single history texel at zero velocity. When the unjittered camera matrices match, the renderer clears
   camera velocity to zero and still draws the motion vectors of moving objects.
   At a quarter pixel per frame and above it uses the usual moving
   weights and clipping. A cut or target change restarts accumulation. This adds no buffer or pass.
   Render scale below 1 renders the 3D part smaller. Tone mapping scales it to the target,
   or MetalFX does (below), whose temporal upscaler takes the place of TAA's resolve.
4. With rain, its streaks and splashes, with snow its flakes, on the anti-aliased (and upscaled) HDR image; then the
   scene's particle systems and trails ([Particles](particles.md#in-the-frame): stepped by compute or on the CPU,
   drawn back to front against the scene's depth); then game `PostHdr` passes.
5. **Bloom**: a threshold with a soft knee, a chain of downsamples and upsamples, and the sun's glare in it (below).
6. **Tone mapping** into the target (ACES or AgX, exposure times the eye's adaptation, vignette, dither; sRGB and
   UNORM targets get the same display values; HDR output below), FXAA when selected, then game `Overlay` passes. The app draws ImGui after the
   game.

Shading (`quench/Surface.hlsli`): GGX specular and Lambert diffuse for the sun and the local lights, the sky as
ambient and as a reflection that blurs toward the ambient with roughness, height fog (TrailForge's `shadeSplitEnv`
without its game terms).

### Sky and sun

The sky is TrailForge's: single scattering in a flat exponential atmosphere (Rayleigh and Mie, Kasten-Young air mass),
scaled to the palette's zenith brightness and mixed with the horizon-zenith gradient, which also stands alone as the
simpler model (`Environment::atmosphere = 0`). Ozone takes the green that this leaves at a low sun. By day the light
near the horizon is scattered far below the ozone, so only a part of that layer counts there: with all of it the horizon
was a lilac band, seen best from high over the haze. The formulas belong to a flat earth and end at the level of the
eye. From an aircraft the horizon lies lower, so the last degrees of the sky are bent to go on down to it
(`quenchSkyAir` in `Sky.hlsli`). The sun disc (`Environment::sunDisc`, `sunAngularRadius`) is added to the sky radiance,
the sky being light scattered in front of the sun, with at least 4 times the sky's luminance at the sun's centre
(`QUENCH_SUN_OVER_SKY` in `Sky.hlsli`). At a low sun the scattering sky's Mie peak is brighter than the palette's disc
(computed from the shader: 0.14 times at 5 degrees elevation, 0.57 at 10, equal at 14); TrailForge's disc replaced the
sky and showed as a darker circle in the glow there.

In SDR, below about 15 degrees the glow within 5 to 8 degrees of the sun is also above the tone curve's white point
at the palette's exposure, so disc and glow are both white and the disc is not visible as a disc; from about 20
degrees it is (25 degrees: disc 255, sky next to it 251 to 253). In HDR output the disc stays above the glow
(`render.renderer_sun_disc_outshines_its_glow`: sun at 9 degrees, headroom 8, disc 7.95 against at most 5.72 in the
glow; in SDR the disc is never darker than the glow). Nothing lowers the exposure in front of a bright sky
([eye adaptation](#eye-adaptation) only opens in the dark).

### The sun's glare

`RenderSettings::sunGlare` (0 by default, 1 as much as a clean lens or an eye) draws what a lens makes of a sun in the
picture: a veil of light around it that whitens leaves and clouds near the sun, a star of eight soft rays, and
`sunGhosts` times the reflections between the lenses, on the line through the middle of the picture. The veil is the
CIE's glare spread function (Vos and van den Berg 1999, its first terms). The star and the ghosts are drawn to look
like a camera's.

A pass of one texel compares the picture at 28 places of the sun's disc with the disc's own brightness. Whatever
stands before the sun dims the glare by as much as it hides, a palm's leaves as well as thin cloud, and the result is
held over a few frames. The glare stands around the middle of what shows of the disc, and its heart is round, so a sun
half set lights the sea under it without its hidden half showing there. Sources: `src/render/SunGlare.cpp`,
`src/render/shaders/glare.hlsl`. The glare goes into the bloom's target, so it needs `bloom`, and the path tracer's
frame has none. `RenderStats::sunGlare` tells whether it was drawn. Use it by day and at sunset; at night the
directional light is a moon.

### Haze over the sea

`Environment::hazeDensity` (extinction of green light at `fogBaseHeight`, 1/m, 0 by default, a fair day about 4e-5)
puts a layer of moist air over the scene that thins by e every `hazeHeight` metres. The long way through it toward
the horizon scatters the light many times and glows nearly white (`hazeColor`, the radiance of a deep layer of it
across the sun's direction). A short way is a pale turquoise veil. The result is a band of light on both sides of the
horizon in place of a hard line between sea and sky. `hazeForward` (0..1) says how much of its light goes on toward
a camera that faces the sun.

The sky, the clouds, the water's reflection and every surface have the same haze (`quench/Sky.hlsli`,
`quench/Fog.hlsli`), and it adds to the height fog. `daylightFor` fills in a `hazeColor` that fits its palette; the
density is the game's to set. The glow has to be brighter than the sky above it and the sea below: a layer that is
merely tinted reads as a painted stripe.

Every surface's haze needs the sky behind it. The renderer works that out once a frame for 17 bearings around the
horizon (`src/render/SkyAir.cpp`, `FrameUniforms::hazeRing`), closer together toward the sun, and a pixel reads
between two of them. `SkyAir.cpp` holds the sky of `quench/Sky.hlsli` a second time for that: change both together
(`renderer_air_around_the_horizon` compares them).

### Twilight

`Environment::twilight` is the light that stays in the air around a sun at the horizon or below it, as radiance on the
horizon under the sun (0 by default, about 1 at sunset). It draws an arch along the horizon: orange, gold above it, a
pale straw higher up, sinking after the sun. On the far side a rose band climbs over the shadow of the earth. Low
clouds and the haze take its light as well, and clouds catch the last of the sun by their own height
([Clouds](weather.md#clouds)).

`skyHorizon` and `skyZenith` then hold the blue of the sky alone, `atmosphere` goes to 0 and `sunGlow` fades. Keep the
band to about 9 degrees below the horizon, dimmer and redder, and hand over to the night's colours there: on
photographs it is the last colour to go. A sky that turns pink or violet as a whole looks painted. The directional light
has to stay the sun until then: the arch stands over it. `daylightFor` does not set a twilight.

### Night sky

Set `Environment::starIntensity` to 1 for a clear night and fade it to zero through twilight.
Set `moonDisc` to use the directional light as a moon. Choose a cool `sunDisc` radiance,
`sunAngularRadius` in radians and `atmosphere = 0` for the night gradient. The terminator
is procedural. The illuminated face samples a [NASA lunar albedo map](../src/render/stars/CREDITS.md#lunar-albedo).
The shadowed limb retains the sky and halo in front of it. The same light illuminates the waves. The visible sky
places these sources behind clouds and haze. The reflection cube omits compact sources.

The [star data](../src/render/stars/CREDITS.md) represent a fixed sky at 25° N and local sidereal
time 01h48m. World +X is east and −Z north. The first frame with stars or a moon uploads a 384 × 384
RGBA8 lookup (576 KiB). The four unused corners store a 96 × 96 Moon
with four filter taps per texel. Each star cell holds one source, so close doubles can merge. The visible
sky samples it once per direction. The engine does not track the date or rotate the catalogue.

### Clouds

Since 2026-11-07 (stage 13, part 1; [Weather](weather.md)): `Scene::setWeather(const weather::Weather&)` gives the
scene a weather (a copy, set again after each `Weather::update`; `clearWeather()` removes it), and
`RenderSettings::clouds` draws its clouds: `Off` (the default), `Layer` (a 2D layer 400 m over the cloud base, the fallback
and the cheapest setting), `Relief` (the marched clouds with less detail, for less) or `Volumetric` (raymarched cumulus, towering cumulus, cumulonimbus, stratus and cirrus after
Nubis, at `cloudResolution` of the render size, accumulated over frames with `cloudTemporal`, `cloudSteps` along a
ray). A closed cover lets a third of a clear day's light through under stratus and a tenth under a storm;
`cloudAdaptation` (0.35 by default) says how far the exposure follows
([Weather](weather.md#light-under-the-clouds)). `cloudShadows` shades the sun's light on surfaces through a 24 km cloud shadow map around the camera, on the
plane y = `cloudShadowHeight` (the clouds below it cast no shadow), with shadow maps and with ray-traced sun shadows; `skyCubeSize` and `skyCubeFacesPerFrame` keep a cube of the sky with its
clouds that surfaces reflect (and SSR's misses). Without clouds, or with `skyCubeSize` 0, they reflect a cube of the
clear sky, drawn again when the sky changes. As the cover around the camera closes, the sky's ambient light
moves toward a deck's grey, the ground's ambient light and the fog follow. The traced effects' misses see the sky
blended toward that grey by the cover, not single clouds. Timed ranges `cloud_noise` (once), `weather` (the weather map, the heaps' map and volumes, and the cloud shadow map), `clouds` (the march and its accumulation) and `sky_cube`. `FrameUniforms`
`cloudShadow`, `skyCube` and `overcast`, surface samplers 14 (the shadow map) and 15 (the cube); both are bound in
the HDR pass (without clouds a placeholder and the clear sky's cube), and `quench/Clouds.hlsli` reads them. Since 0.14.0 the clouds are also
drawn in front of surfaces when the camera or the scene's top reaches the cloud base
(`RenderStats::cloudsOverScene`): the HDR pass is then cut in two, the opaque surfaces, the sky, the water and what lies
on them (`MaterialDesc::onSurface`), a fullscreen pass that blends the clouds over the surfaces by where the march found
them along each ray, then the other transparent surfaces and the Transparent-stage game passes in a second half that
loads the image and the depth; the shadow map
also holds the clouds' height, so a surface above them is in the sun ([Weather](weather.md#clouds-in-front-of-the-scene)). Test
`renderer_clouds_shadow_the_ground` on every backend variant; the costs in [Weather](weather.md#cost).

### Rain

Since 2026-11-07 (stage 13, part 2; [Weather](weather.md#rain)): `RenderSettings::rain` (`Off` by default, `Low`,
`Medium`, `High`) draws the rain of the scene's weather where its precipitation falls. A **rain occlusion map** (the
shadow casters drawn along the rain into a 512² depth map over 128 m around the camera, without the cascades' slope
bias; timed range `rain_map`) keeps the rain and the wetness from under roofs and gives the cover over the camera (`RenderStats::rainCover`, read
back a few frames late), and since 2026-12-10 a **memory** of how far down the rain has reached in the last minutes,
which surfaces get wet by (a swaying palm's or parasol's moving shadow in the rain left patches of dry ground that
came and went every frame). **Surfaces** get wet where the rain has reached them lately, by the weather's remembered
wetness (`quench/Rain.hlsli`, `quenchApplyRain` in the surface entries and the G-buffer entry): darker and glossier,
standing water in the hollows of materials with `MaterialDesc::puddles`, rings of drops on it and on `water`
materials; `MaterialDesc::wetness` (1 by default) scales it, `QUENCH_SURFACE_NO_RAIN` opts a surface file out.
**Streaks and splashes** (procedural instances around the camera; range `rain`) are drawn after TAA and upscaling
and tested against the depth in the shader. With clouds, `rainShafts` (on by default) marches the **shafts** of
rain under raining clouds at a quarter or half of the render size after the HDR pass (range `rain_shafts`), and
`rainbow` (off) adds a rainbow to them. Surface sampler 14 holds the **weather maps** since: one Rgba16Float texture
of the clouds' shadow, the rain occlusion map and the wetness grid (`QUENCH_WEATHER_MAPS_*` in
`quench/SceneUniforms.h`); `FrameUniforms` `rainViewProj`, `rain`, `rainGrid` and `MaterialUniforms::weather`. Tests
`renderer_rain_wets_the_open_ground`, `renderer_rain_wetness_remembers_the_rain` and `renderer_rain_shafts_from_afar`
on every backend variant; the costs in
[Weather](weather.md#cost).

### Snow

Since 2026-11-08 (stage 13, part 3; [Weather](weather.md#snow)): where the weather's temperature makes its
precipitation snow, `RenderSettings::snow` (`Off` by default, `Low`, `Medium`, `High`) draws **flakes** that flutter
and drift with the wind (procedural instances around the camera after the rain's streaks; range `snow`), and the
weather's remembered **snow cover** whitens surfaces that face up where the snow reaches them (`quenchApplySnow` in
the surface entries and the G-buffer entry, after `quenchApplyRain`; patches that close as it deepens).
`MaterialDesc::snow` (1 by default) scales it, `QUENCH_SURFACE_NO_SNOW` opts a surface file out. The rain's
occlusion map, its shafts (denser and whiter where it snows) and the weather maps (the snow cover beside the
wetness grid) serve both; the rain is not drawn where it snows, nor the flakes where it rains. `FrameUniforms::snow`
and `MaterialUniforms::weather.w`; `RenderStats::snow`, `snowAtCamera`, `snowShareAtCamera`, `snowFlakes`. Tests
`renderer_snow_covers_the_open_ground` and `renderer_snow_shafts_from_afar` on every backend variant; the costs in
[Weather](weather.md#cost).

### Wind and lightning

Since 2026-11-08 (stage 13, part 4; [Weather](weather.md#wind)): the weather's wind with its gusts and eddies
(`weather::Wind::gusts`, `turbulence`) carries the rain's drops and the snow's flakes off their mean paths and turns
their streaks, in the same field a game's `Weather::windAt` gives. `FrameUniforms` `windAir`, `windSpeed` and
`windTime` hold it for any shader (0 without a weather): `quench/Wind.hlsli` has `quenchWindAt(p)` and
`quenchWindSway` / `quenchWindSwayAbout`, which bend a plant's vertices and normals downwind in a surface shader's
`QUENCH_SURFACE_VERTEX` function (build `surface_shadow_vs` too, so that its shadows sway); the motion vectors, the
acceleration structures and the rays see the plants unbent, and the rays pass the back of a single-sided plant
(a trunk), whose lee side is drawn inside the trunk the rays meet ([Surface shaders](#surface-shaders)).
`RenderSettings::lightning` (off by default, with
clouds) lights the clouds around each of the weather's flashes within 30 km (`Weather::strikes`) and the scene's
ambient light by their distance. Bolts are drawn under the storm deck only (`stormSky`, one channel at a time), and the
thunder is the game's (`audio::WeatherAudio::strike`).
`RenderStats::lightning` and `lightningFlashes`. Tests `renderer_wind_sways_plants` and
`renderer_lightning_lights_the_storm` on every backend variant; the costs in [Weather](weather.md#cost).

### Particles and trails

Since 2026-11-08 (stage 14; [Particles](particles.md)): particle systems (`Scene::addParticles` with a
`particles::ParticleDesc`: spawns by rate, distance and bursts in a point, sphere, box, disc or along a path; gravity,
drag, curl noise and the weather's wind; size and HDR color over the life, twinkle, additive or alpha blending,
camera-facing or stretched along the motion, soft against the scene) and trails behind points a game moves
(`Scene::addTrail`, `moveTrail`: smooth camera-facing strips that thin and fade toward the tail, a glow at the head,
sparkles shed into a system). `RenderSettings::particles` (`Gpu` by compute, the default, `Cpu` or `Off`) and
`particleDensity`; `RenderStats::particleSystems`, `particles`, `particleSlots`, `particleSpawns`, `trails`,
`trailVertices`. They are drawn after TAA and upscaling, glow through bloom, are fogged and are not in the ray
tracing structures or the path tracer's frames.

### Water

Since 2026-12-03 (stage 16; [Water](water.md)): a sea on the scene, or a pond in a rectangle (`Scene::setWater` with
a `water::WaterDesc`: a level, a sea state of wind, fetch, depth and swell, how the water looks, and bounds;
`clearWater`).
Its waves are a spectrum sampled in four cascades and evaluated every frame at `View::time`, by compute passes (an
inverse FFT) or on the CPU, into array textures; its surface is drawn in the HDR pass after the sky from rings of a
grid around the camera out to the horizon, over copies of the image and the depth: the sky's reflection and the
sun's glitter with the roughness of the waves a pixel does not resolve, what is under the water bent and dimmed per
colour by its depth, the water's own colour where no bed shows, light through crests, the foam of breaking crests,
the sun's shadow maps, the clouds' shadow and the fog. The frame's point and spot lights light it too, by the screen
tiles they reach: a glint, their light on the foam, and the light the water scatters toward the viewer, so a lamp
under the water glows in the water's colour (no shadows; [Water](water.md#in-the-frame)). `RenderSettings::water`
(`Off`, `Low`, `Medium` the default, `High`) and `waterCompute`; `RenderStats::water`, `waterCompute`, `waterModes`,
`waterRings`, `waterTriangles`, `waterHeight`, `waterLights`. A scene without water costs nothing.

Parts 2 to 4 (the same day), each with nothing to pay where a scene does not use it:

- **Shores**: instances marked `InstanceDesc::waterBed` (`Scene::setWaterBed`) are the ground under the water. A bed
  map (the depth over them from straight above, two squares around the camera and a wide third for a water that
  [clears over a deep bed](water.md#colour-by-depth), drawn when a square moves: the range `water_bed`) fades the waves toward the waterline, and foam breaks over shallows and washes up beaches
  ([Water](water.md#shores)).
- **The scene's reflection** (`RenderSettings::waterReflections`, `Medium` and `High`): a march through the copied
  depth, 12 or 24 steps, in place of the sky's reflection where it meets something
  ([Water](water.md#the-scenes-reflection)).
- **Caustics** (`waterCaustics`, `Medium` and `High`) on what lies under the water, from the surface's curvature.
- **The weather on it**: the rain's rings near the camera and the gusts' darker patches, with a scene's weather.
- **Wakes** (`Scene::addWake`, `setWake`, `removeWake`; `waterWakes`): the waves and the foam of moving bodies in a
  map simulated around the camera, and their tracks in a wider one (the range `water_wakes`; [Water](water.md#wakes)).
- **From under the water**: when the camera's lens reaches the surface, a fullscreen pass draws the water between
  the eye and the scene and the surface is shaded from below (the sky in Snell's window, the mirror outside it);
  the rain and the snow are not drawn under the level ([Water](water.md#under-the-water)).

`RenderStats::waterBedInstances`, `waterBedLayers`, `waterBedDraws`, `waterWash` (how high the water runs up a shore,
m), `waterReflectionSteps`, `waterCaustics`, `waterWakes`, `waterWakeSteps`, `waterWakeMap` and `waterUnder` say what
ran. The water is not in the ray tracing
structures or the path tracer's frames, writes no motion vectors of its own, and a scene has one.

### Distant detail

A game can soften distant scenery and spend less work on it independently.
All three controls in `RenderSettings::distanceDetail` are neutral by default.

```cpp
settings.distanceDetail = {.start = 35.f, .end = 110.f, .blur = true,
                           .lodScale = .9f, .stopMotion = true};
```

The transition uses smoothstep on depth along the camera's forward axis in metres.
A negative start or an end at or before the start disables the range.
With blur enabled, tone mapping reads the reversed depth and filters a 3 × 3
neighbourhood in the HDR image. At full range the result blends 68% of the
binomial filter with 32% of the original colour to preserve fine foliage.
Sharper neighbours lose weight and the remaining weights are normalised. TAA sharpening fades with distance. This uses
the existing tone mapping pass before FXAA and overlays. Sky pixels have zero reversed
depth. As star intensity rises from zero to 0.5, the blur fades off those pixels.
Distant geometry keeps the same filter.
Blended surfaces without depth writes use the depth behind them. The reference
path tracer skips this filter. Leaving blur off selects the original shader and
does not require keeping depth for this effect.

For a mesh with an existing switch distance, call
`detail.reduced(depth, distance, switchDistance, wasReduced)` using view depth
and the distance to the object's centre. At full range the switch distance is
multiplied by `lodScale` clamped to 0–1. An already reduced object returns at
88% of the threshold to avoid oscillation. The game supplies the meshes.
Multiply decorative motion by `detail.motion(depth)`. At zero, set the visible
mesh to its rest pose once and skip subsequent animation work. Resume from
the current time when returning. Keep gameplay, physics and root motion running.
See [Water](water.md#demo-and-tests) for the tree and wind example.

### Tone mapping and HDR output

`Environment::whiteBalance` sets the camera's red and blue gains relative to green in scene-linear RGB. Its default is (1, 1). SDR and HDR output apply these gains to the scene and bloom before the tone curve.

After white balance, exposure and vignette, `Environment::shadowGain` scales each RGB channel
with a weight of `0.18 / (0.18 + Y)`, where Y is the exposed linear luminance. At middle grey
the gain has half its strength. `Environment::saturation` then scales the distance of each channel
from the new luminance. Zero gives greyscale. Both controls default to unity and operate on
the scene and bloom before the SDR or HDR curve. The UI keeps its own colours.

Exposure and vignette scale the scene before the tone curve, as a lens does: applied after it, the vignette lowers the
white point toward the edges, and a clipped sun near the top of the frame came out darker than the less darkened sky
below it. ACES is Narkowicz's fit with a pre-exposure of 0.6; AgX is Sobotka's with the "punchy" look.

#### Eye adaptation

`RenderSettings::eyeAdaptation` (0 by default, 1 full) lifts a picture that is dark as a whole: inside a wood, in a
cabin, under a bridge. The factor for the exposure is `(0.14 / mean)^eyeAdaptation`, between 1 and 2.6, where `mean` is
the mean of logarithms of the exposed picture over 24 x 14 samples, its middle counting for more. A picture of
ordinary brightness is left alone and none is darkened, so the exposure stays the game's. The factor opens over about
0.9 s, closes over about 0.35 s and starts over at a `View::cut`. It is one texel on the GPU
(`src/render/EyeAdaptation.cpp`), nothing is read back. A game at night or in a storm that wants its darkness turns it
off or down.

**Looking out of a dark room.** A bright window can bring the mean above 0.14 while much of the room is in
shade. Increasing `eyeAdaptation` alone then does nothing. Reduce `RenderSettings::eyeHighlightWeight`
(default 1, clamped to 0 through 1) to let the eye favour the shaded foreground. For example, try

```cpp
settings.eyeAdaptation = .8f;
settings.eyeHighlightWeight = .25f;
renderer.setSettings(settings);
```

In the meter only, take the luminance after exposure and cloud compensation, before bloom. Clamp it to
[0.004, 4], take its logarithm in stops relative to 0.14 and scale only the positive stops by
`eyeHighlightWeight`. Average those stops with the usual spatial weights. The target gain is
`clamp(exp2(-eyeAdaptation * averageStops), 1, 2.6)`. At 1 the original meter is unchanged. At 0 a bright
opening counts as grey. Its area always counts. A view filled with daylight therefore returns to the game's
exposure even with the weight at zero. An entirely dim picture responds the same at every weight.

One gain acts on the whole HDR picture going into the tone curve. The view outside can approach white on an
SDR display while the room becomes legible. The meter leaves the lights, reflections and shadows in scene
space alone. UI drawn after tone mapping keeps its original brightness. There is no spatial mask to align
with a particular doorway. If the sky occupies most of an ordinary outdoor view, keep the default weight.
Interpolate the setting when entering a sheltered area. Advance `View::time` normally and reserve
`View::cut` for discontinuities. Check the first and settled frames looking towards and away from the
opening, then walk through in each direction without a cut.

`render(..., output)` takes a `gpu::DisplayOutput` (the app passes `Frame::output`): with
`SwapchainComposition::HdrExtendedLinear` and an `Rgba16Float` target the renderer writes linear BT.709 values with
paper white at `output.paperWhite` and at most `output.headroom` times it. The HDR curve is the SDR curve while the
largest channel stays below a knee (display value 0.6, `render::kHdrKnee`); above it an exponential shoulder starts
with the SDR curve's slope at the knee and approaches the headroom, and the color is scaled by the shoulder over the
SDR curve, so hue and saturation stay those of the SDR image. Headroom 1 gives the SDR image (the renderer test: at
most 2 levels apart, below the knee identical within 0.002). `include/quench/render/ToneMap.h` has the same curves on
the CPU (`toneMapSdr`, `toneMapHdr`, `hdrKnee`) for tests and for content set relative to the knee (the demo's
panels). Any other output into a float target, and `Hdr10` (PQ), give SDR values with one warning: the PQ encoding is
not written, because Apple's EDR path is extended linear and a PQ reference white cannot be checked without an HDR
display. FXAA in HDR finds edges on display values clipped at paper white. How the app chooses the output, draws the UI
and captures HDR frames: [App shell](app.md#hdr-output).

### Cut-out and translucent shadows

Cut-out casters (`alphaCutoff > 0`) are drawn into the cascades with their surface's `surface_vs` and
`surface_shadow_fs`, which runs the surface function and discards below the cutoff, as `surface_fs` does: texture
alpha, base color alpha, vertex alpha or an opacity the surface computes. Solid casters without a cutoff keep the
position-only pass.

Translucent casters (`ShadowMode::Translucent`, the default of alpha-blended materials) are not in the depth. Each
cascade that has them gets a transmittance map: one layer of an `Rgba16Float` texture array at half the shadow map
size, cleared to white, made when a frame first has translucent casters (24 MiB at the default 2048 and 3 cascades,
half the depth array's 48 MiB; none in scenes without them). `surface_transmittance_fs` writes the light the surface
lets through, `(1 - a) * lerp(1, hue, a)` with `a` its opacity and `hue` its albedo over the brightest channel (a
grey surface passes `1 - a` in every channel, a colored one tints toward its color as far as it is opaque), blended
by multiplying, so overlapping casters multiply; alpha keeps `1 - depth` of the caster nearest to the sun (blend
`Max`).
For each sampled texel a receiver lit by the sun starts to take the tint two map texels behind the caster
(in shadow depth) and takes the full tint at four. The renderer filters the light lost at each texel after
the depth test. This keeps the shadow continuous when a sloping pane is close to the receiver. The footprint
matches four bilinear reads centred half a texel either side of the projected point (nine texel loads in all).
With `shadowFilter = 0` it matches one bilinear read (four texel loads). The sun's direct light takes the
filtered tint and the ambient darkens by its luminance. A receiver in solid shadow skips the map.

Why a map and not dithering alone: the map gives a smooth, colored shadow whose darkness follows the opacity
(`render.renderer_translucent_shadows_follow_opacity`: opacity 0.25, 0.5 and 0.75 pass 0.749, 0.504 and 0.249 of the
light, a red caster of opacity 0.5 passes 0.504 / 0.280 / 0.280 for the expected 0.5 / 0.278 / 0.278), costs a pass
only in cascades with translucent casters, and opaque-only frames shade as before (their captures are bit for bit the
same). The fallback (`TranslucentShadows::Dithered`, also selectable) dithers the opacity into the depth map with a
4 x 4 ordered pattern and lets the shadow filter smooth it: grey and grainy, overlapping casters shadow like the most
opaque one (their patterns coincide); the same test measures 0.504 at opacity 0.5.

### Area lights

Stage 12. `LightType::Rect`, `Disk` and `Tube`: `position` is the center, `direction` the normal of a rect or disk
(the way it shines), `tangent` the direction of a rect's width or a tube's axis; `LightDesc::size` is a rect's width
and height, a disk's radius (x) or a tube's length and radius. `twoSided` makes a rect or disk shine from both faces;
a tube shines all around. `color * intensity` is the radiance of the surface, `range` the distance from the shape
where the light fades to zero.

- **The shape is drawn.** The scene keeps a mesh, a material and an instance per area light (outside the scene's
  counts and handles) and moves them with `setLight`: an emissive surface of the light's radiance, so what is seen
  matches what lights, in the raster and in the path tracer. The back of a one-sided rect or disk is black and
  occludes; a tube is an open cylinder. The shapes cast no shadows of their own light (visibility rays skip them).
- **Raster: linearly transformed cosines** (Heitz et al. 2016) for the diffuse and the GGX specular light, with the
  fitted 64 x 64 tables of `selfshadow/ltc_code` (BSD-2-Clause, [Dependencies](dependencies.md#added-in-stage-12);
  turned into `src/render/LtcTable.inc` by `tools/make_ltc_table.py`), a 2-layer `Rgba32Float` texture read with
  manual bilinear loads (fragment sampler 12 of the surfaces, 6 of the ray hits). A rect is integrated as a polygon
  clipped to the horizon, a disk as an ellipse (Heitz and Hill 2017), a tube as a line integral times its diameter
  (no end caps). `quench/AreaLights.hlsli` holds the integrals; `quenchDirectLight`'s callers in `Surface.hlsli`
  (the standard surface and custom ones built on it) get them without changes. This runs on every backend.
- **Ray-traced shadows**: area lights with `castsShadows` are among the `localLightShadows` (at most 4, the nearest
  first): one ray per pixel and light toward a uniform point of the shape (a second point when the first is behind
  the surface or on the dark side), so the penumbra widens away from the caster; the temporal denoiser filters it like
  the other local lights. The visibility multiplies the LTC light (the light's mean visibility over its area, not
  weighted by where on the shape the light comes from). Without ray tracing they are unshadowed, or since
  2026-11-07 (0.11.0) take shadow maps soft by their shape where `localShadowMapSize` is set
  ([below](#local-light-shadow-maps)).
- **Path tracer**: next-event estimation picks one of the lights at random and an area light's point uniformly over
  its area (a tube over its facing half), and BRDF samples that hit a shape count with multiple importance sampling
  (power heuristic), so small bright lamps and large dim panels both converge.
- **Ray hits** (reflections, indirect light, the probe grid) light their hits with the area lights' LTC; rays do not
  see the shapes' emission (in the real-time frame the LTC covers it).
- **Tests** (all three backends, the traced ones on the native backend): `renderer_area_lights_match_their_integrals`
  against a CPU integral of the BRDF over each light's surface: rect -2.3 %, disk -1.2 %, tube -4.7 % (no end caps);
  a rect facing the camera shows 0.498 for its radiance 0.5. `renderer_path_tracer_area_lights` (1024 samples): rect
  +0.4 %, disk -2.4 %, tube +0.6 %. `renderer_ray_traced_area_light_shadows` (a 1 m box under a 1 m square): lit
  0.000 in the umbra, 0.326 in the penumbra, 0.961 in the open. `renderer_area_light_shapes_follow_their_lights`:
  the shapes move, turn, change sides and type and go with their light.

### Many lights

Since 2026-11-14 (asked for a game set inside a space station, where every lamp is a local light): a frame takes up
to 64 local lights, the nearest to the camera of those whose reach is in view (16 before), of which at most 8 area
lights as before. What keeps 64 lights affordable is that a surface does not shade all of them:

- **Screen tiles.** The render target is laid out in 20 x 12 tiles whatever its size. For each light the renderer
  takes the sphere it reaches (`LightDesc::range`, plus the shape's radius for an area light), its box in view
  space, and the rectangle of tiles that box projects to: never smaller than the sphere. A light whose sphere
  reaches the camera's plane, and a directional light, are in every tile. Each tile gets the set of its lights as
  64 bits.
- **No new binding.** The sets ride in the light uniforms (`LightUniforms::tiles`, a `float4` per tile holding the
  bits as three whole numbers of 24 bits, which a float carries exactly), so every backend and every surface
  shader gets them with what it already binds; the block grew from 1.3 KB to 9 KB, pushed a few times a frame.
- **In the shader** (`quench/Surface.hlsli`, `quenchLightTile`, `quenchLightInTile`): the pixel's tile from its
  position, then the loops over the punctual and the area lights skip a light whose bit is not set. A game's
  surface functions need no change.
- **Rays.** A ray's hit is anywhere in the world, not in a screen tile: ray hits and the path tracer use the
  nearest `QUENCH_MAX_RAY_LIGHTS` (16) of the frame's lights, `LightUniforms::count.z`, exactly the lights they
  used before. The passes that trace or filter the shadows of local lights look through all of them for the (at
  most 4) that have a channel.
- **`RenderSettings::lightTiles`** (on): off puts every light into every tile, the picture of before at the cost
  of before, to compare. `RenderStats::lightTileRefs` is the number of lights per tile summed over the 240 tiles.
- **Not a clustered renderer:** the tiles have no depth slices, so a light far behind or in front of a surface on
  the same part of the screen is still shaded there (its range window gives 0). That suits a view from above;
  a long corridor seen along its length gets less from it.

Checked 2026-11-14 on the Mac (M4 Pro), Release: `renderer_many_lights_by_screen_tiles` (40 lamps over a ground:
the picture with tiles equal to the one without, pixel for pixel, on SDL GPU's Metal driver, the native backend
and Vulkan through MoltenVK; 1.0 lights per tile on average against 40; 70 lights in view: 64 used); the 180
render cases of the two Metal variants passed (the ray-traced ones on the native backend), and every golden image
of the demo is unchanged on the three backends. Cost in the demo's section 17 (64 lamps standing still, 1920 x
1080 offscreen on the native backend, the median GPU time of a frame over 3 s): 8.0 ms with tiles and 13.4 ms
without at a reach of 4 m (9.6 lights per tile on average); 10.3 ms and 13.6 ms at 8 m (31.8 per tile). The frame
without lamps was not measured. Not run: on the screen, in a browser (the WGSL of the changed shaders is not
built here), on a phone, on Windows.

### Lamps' images in smooth surfaces

Since 2026-12-09 (after 0.22.0, asked for Serein Baths: its string of bulbs showed in the wet court as dots that
changed every frame). A small bright lamp is the worst case of a stochastic reflection: of the rays a wet floor
sends out, one in many ends in the lamp, so its image is a few very bright texels among dark ones, different every
frame, whatever the filter (one ray per 2 x 2 pixels and a 4 x 4 resolve for the reflections of the screen, one ray
a pixel and the temporal filter for the traced ones). The lamp's own light does not help: its range ends a few
metres from it, and the floor that mirrors it toward the camera is farther.

`LightDesc::highlightRange` (point and spot lights, m; 0: off) draws that image analytically, as far as it says,
and `LightDesc::highlightRadiance` says how bright the lamp is:

- **What is drawn.** The reflection of a sphere of `sourceRadius` that glows with `highlightRadiance`, the
  radiance of the lamp's surface as its mesh shows it (its material's `emissive`): GGX toward the sphere's point
  nearest the mirror direction, the peak lowered by how much wider the sphere makes the lobe,
  (alpha / (alpha + radius / 2d))^2, so that the light it reflects stays (the representative point of Karis 2013;
  `quenchLampHighlight` in `quench/Surface.hlsli`). A mirror shows the lamp's disc, a wet floor a streak toward the
  viewer, as long as the floor is rough and the view grazing. It is what reflection rays bring of the lamp's mesh
  in the mean, so the image is never brighter than the lamp that is seen beside it. Without `highlightRadiance`
  (negative, the default) the sphere glows as the light's intensity says, color x intensity / (pi radius^2): for
  a game's light that is usually far more than its lamp's mesh glows with (Serein Baths' bulbs: 316 against 4 at
  first), and the image then outshines the lamp. That was the first version of 2026-12-09, which the user found
  unreal; since 2026-12-10 the radiance has its own field.
- **In place of the light's highlight.** On a smooth surface such a lamp shows as its image at any distance: within
  `range` the light's own specular highlight, a point's and as strong as the light, is taken out by as much as the
  image shows (`quenchDirectSpecular`), so the lamp's reflection does not change in brightness where its light
  ends. The diffuse light is the light's own and ends at `range`; rough surfaces keep the light's highlight.
- **Where.** On opaque surfaces built on `Surface.hlsli` with a roughness below 0.3 (all of it below 0.22): a
  rougher one would spread every lamp around into a sheen. The image has a spot light's cone (a disc that glows
  downward turns its edge to a far floor: Serein Baths' pendants), a shadow (next) and, beyond the light's range,
  the surface's ambient occlusion (the material's, times the traced or screen-space one): dark at the foot of what
  stands on the floor and under what covers it. It fades to zero at `highlightRange` as the light does at its
  range. On a scene's water: below.
- **Its shadow** (2026-12-10; the first version had none, and the user called leaving it out a mistake: a lamp
  behind a wall showed in the floor before the wall). What hides the lamp from a point of a surface hides the
  image there. A frame that traces rays (any traced effect; not the path tracer, not with local light shadow maps)
  gives one of the four channels of the local lights' ray-traced shadows to the images
  (`LightUniforms::lampLow.w`; lights with ray-traced shadows of their own then get three at most;
  `RenderSettings::lampImageShadows`, on by default). For each pixel the shadow pass (`rt_shadow_local_fs`) takes
  the lamp nearest the pixel's mirror direction, of `LightUniforms::lamps` and within 32 degrees of it (GGX of the
  roughest surface that shows an image is under a hundredth of its peak there; no lamp, no ray), and casts one ray
  from the surface to the lamp's centre, which ends at the lamp's shape and reads cut-out textures and tinted
  glass as the lights' own shadow rays do. Every image at the pixel is multiplied by what the channel holds (a
  light with a traced shadow of its own keeps its own channel). So the wet floor before a planter shows the
  planter's mirror image as a dark shape across the streaks, and a lamp behind a wall is not in the floor before
  it. The shadow is hard, and where it is the only local channel it is written without the denoiser. Without ray
  tracing (reflections of the screen, SDL GPU, the fallbacks of a phone or a browser) the image has the ambient
  occlusion only, as before.
- **On the water** (2026-12-10; the user's screenshot of Serein Baths' pool at night: orange dots all over the
  water). The water's reflection of the scene is one mirror ray a pixel through the copied depth, and over chop
  every pixel's ray goes its own way: a few end in a globe. The march now takes no hit where the pixel it ends at
  shows such a lamp (the camera's line through that pixel passes within 2 x `sourceRadius` of the lamp and what
  the pixel shows is not nearer than the lamp; the place the ray reached says little, since the march takes a ray
  that passes well behind something thin for a hit: `waterLampAt` in `water.hlsl`), and the water draws the lamp's
  glint itself: GGX over the roughness of the waves a pixel does not resolve, toward the sphere's point nearest
  the mirror direction, as bright as `highlightRadiance`, the peak lowered as on surfaces, a spot's cone, fading
  at `highlightRange`. A lamp with an image has no other glint on the water (within its range the tile loop leaves
  its highlight to the image). Where the mirrored ray met the scene nearer than 0.9 of the way to the lamp, the
  glint is hidden by as much of that hit as the march shows; the traced shadow channel is not read on the water.
  The lamp's light on the foam and the light the water scatters are as before.
- **How.** Such a lamp is in the frame while its image's sphere is in view, counted among the 64 lights, and in
  the screen tiles only as far as its light reaches. The lamps with an image are one more set of 64 bits
  (`LightUniforms::images`); a smooth surface looks through that set in a loop of its own after the tile's lights
  and drops a lamp by the angle between it and the mirror direction (beyond 2 atan(8 alpha) + 0.1, where GGX is a
  4000th of its peak) before anything else is computed. A frame without such a lamp and a rough surface skip the
  loop.
- **Reflection rays pass the lamp.** Its glowing shape would show a second time, as the dots: a ray of the
  reflections of the screen takes no hit within 2 x `sourceRadius` of such a lamp and marches on, a traced one that
  ends there is cast once more from behind it (`LightUniforms::lamps`, the nearest 32 such lamps, and the box that
  holds them; the precedent is the shape of an area light, which reflection rays do not see either). The water's
  march passes them too (above). So give the lamp's globe a `sourceRadius` of at least half its size.
- **Fireflies of the resolve.** Other small emitters stay stochastic. Since the same day the resolve of the
  reflections of the screen counts the brightest of its 16 rays as no brighter than the next one, and as that much
  less of a hit: a ray that alone found something bright no longer stands out.
- **`RenderStats::lampImages`**: the lamps of the frame that show as their image.
- **Against the rays** (2026-12-10, Serein Baths, a squall at night, traced reflections, 1280 x 720 offscreen on
  the native Metal backend; the same lamps in each build, means of 240 consecutive frames of the tone-mapped
  image): the streaks of the formula lie where the rays' do and are as long. They are brighter: the wet court
  reads 34.1 to 34.2 of 255 on average with rays and the temporal filter, 35.8 to 36.0 with rays and the spatial
  filter (no history clamp: where few rays find the lamp, a pixel's neighbourhood often holds no hit, and the clamp
  to its spread takes the history down), 37.5 to 38.2 with the formula. A mean of tone-mapped frames reads sparkles
  low (each clips), so the rest of the gap is not attributed. The pendants' image is matched to the rays' mean of
  their diffuser (81.9 and 84.8 at its core).
- **Test** `renderer_lamp_image_beyond_its_range` (64 x 64; SDL GPU's Metal driver, the native backend, Vulkan
  through MoltenVK): a lamp 1 m over a floor of roughness 0.2, range 1.5 m: the mirror point 3.6 m from it is black
  without the image and saturated with it (0 and 729 of 765), 2 x 4 pixels above half the peak, 2 m beside it
  black, the floor under the lamp the same (441); black on a floor of roughness 0.8 and with an image range of
  3 m; with a quarter of the glow named as `highlightRadiance` the image is dimmer (597); with a range of 20 m
  the light's own highlight is there (723) and the image of a lamp that does not glow leaves the diffuse light
  alone (42); over a mirror, a red glowing box around a green lamp reflects red while the lamp draws no image
  (247 12 14 from the screen, 247 0 0 traced) and only the lamp's green when it does (0 255 0 both); with a
  board between the floor and the lamp and traced reflections the mirror point is black (0 0 0), and shows the
  lamp through the board with `lampImageShadows` off (0 255 0; where the frame traces rays, the native Metal
  backend: the case ends before these checks on the other two). On the water:
  `renderer_water_shows_a_lamp_as_its_image` (96 x 96, the three backends): a red glowing box of 0.6 m around a
  green lamp 1.5 m over calm water at night, the lamp's light ending 2 m from it: the water shows 52 red pixels
  and no green one while the lamp draws no image, 50 green and no red one when it does.
- **Cost** in Serein Baths (25 lamps with an image among the frame's 35 to 42 lights: the bulbs of two strings,
  32 m, and the bar's pendants, 24 m; a squall at night, 1920 x 1080 offscreen on the native Metal backend, M4
  Pro, medians over 4 s in two views, before and after in one session):
  with reflections of the screen the frame 23.7 to 24.7 and 24.8 to 25.9 ms, of which the HDR pass 11.2 to 12.3 and
  11.7 to 12.7 and `ssr` 1.34 to 1.48 and 1.26 to 1.36; with traced reflections the frame 42.2 to 43.4 and 44.7 to
  45.8 ms, the HDR pass 14.8 to 15.8 and 16.4 to 17.5, `reflections` 11.1 to 11.5 and 9.9 to 10.1. The ranges
  whose work did not change read the same (`prepass` 2.45 and 2.46, `shadows` 7.05 and 7.05, `taa` 0.62 and 0.63).
  With no lamp using it the frame's cost was not measured apart; the tile loop is the one of before.
  On 2026-12-10, with the image in place of the light's highlight (frame medians over 8 s, two runs each, against
  a build whose lamps draw no image): 24.09 and 25.13 to 25.17 ms with reflections of the screen, 43.65 to 43.68
  and 44.52 to 44.67 ms with traced ones.
  Later on 2026-12-10, with the image's shadow and the lamps on the water (the same view and session rules,
  against a build whose lamps draw no image): with reflections of the screen 23.94 to 24.07 and 25.87 to 25.88 ms
  (`water` 5.02 to 5.05 and 6.13 to 6.14, the HDR pass, which holds it, 11.35 to 11.42 and 13.35); with traced
  reflections 42.65 to 42.76 and 48.07 to 48.15 ms (`rays` 6.93 and 10.30, `denoise` 0.96 to 0.97 and 0.97 to
  0.98, the HDR pass 14.98 to 15.05 and 17.17 to 17.19, `water` 5.05 and 6.22 to 6.24). The shadow alone, against
  a build with `lampImageShadows` off: the frame 46.4 to 48.2 and 49.7 to 50.6 ms, `rays` 6.94 to 6.98 and 10.40
  to 10.45; before it was written without the denoiser it took 1.05 ms more (`denoise` 2.02 to 2.03). A shadow
  ray that takes every triangle for solid was tried and read no cheaper (`rays` 10.94 against 10.36 to 10.43), so
  the ray reads the leaves' textures.
- **Limits.** The image's shadow needs a frame that traces rays; without one (Serein Baths at High and below, SDL
  GPU's drivers, a browser) a lamp behind a wall still shows in the floor before the wall unless ambient occlusion
  darkens it. The shadow is of one lamp a pixel, the one nearest the mirror direction of the surface's geometry
  (the normal the depth gives, not the normal map's): two lamps close together in a reflection share it, and it is
  hard where a rough floor would blur the edge of what hides the lamp. On the water a lamp is hidden only by what
  the water's own march through the screen met, not by the traced channel. Not on transparent surfaces' far side,
  not in ray hits or the path tracer (a lamp's image in a reflection of a reflection is missing). A lamp that is
  not a sphere (a tube, a sign) is drawn as one; its radiance is the game's to name, the engine does not read it
  from the lamp's mesh. The user saw the first version in the game's window on the Mac (2026-12-10: the dots in
  the water, the missing shadow); the shadow and the water's glints were seen only in offscreen stills and a clip
  of captured frames on the Mac's native Metal backend; the WGSL of the changed shaders is not built here.

### Decals

Since 2026-11-14 (`render::Decals`, `include/quench/render/Decals.h`): marks laid on flat surfaces of a scene: a
scorch, a splat, a ring, a painted stripe or plate.

- **What a decal is:** a thin quad of the scene on a plane the game names (a point and its normal), 4 mm above it,
  with an alpha-blended material of the standard surface and a soft-edged shape in its texture's alpha. It is lit
  and shadowed like the surface under it, takes fog and wetness as any surface, and casts no shadow.
- **Shapes** the engine makes on first use (128 x 128, white with the shape in alpha): `Disc`, `Ring`, `Splat`,
  `Scorch` (darker toward its middle), `Square`, `Stripes`; or a texture of the game's (`DecalDesc::texture`).
  `color` tints it (linear rgb and opacity), `roughness` makes it wet, `rotation` turns it around the normal.
- **Life:** `life` seconds, then `fade` seconds of fading out, then it is gone (`Decals::update(dt)` once a frame);
  0 stays. A `Decals` holds at most its capacity (256 by default): one more replaces the oldest.
- **Order:** declare the `Decals` after its `Scene` (it removes its instances when it goes).

**Flat decals, not projected ones.** A mark does not wrap around corners or follow curved geometry: one that
crosses an edge sticks out past it, and one on a sphere is a flat plate. For floors, walls and other flat faces. A
projected decal (a box that prints onto whatever is inside it) needs the frame's depth in the transparent pass,
which the renderer does not give a surface today; not built. Decals are alpha-blended instances: they are not in
the ray tracing structures (a traced reflection does not show them) and are sorted back to front, by instance.

**Marks and the clouds.** The material of a decal has `MaterialDesc::onSurface`: it is drawn before the other blended
materials and before the clouds in front of the scene, which cover it as they cover the ground. Set it for every blended
material of your own that lies on an opaque surface or on the water, such as foam, a stain or a baked shade. Without it
the outline of a shaded wood stood out from inside a cloud, as if drawn in snow. Glass, smoke, spray and everything else
that stands free leaves it off. Decals belong on opaque surfaces and water: one on a pane of glass is drawn before the
pane.

Checked 2026-11-14 on the Mac (M4 Pro), Release: `renderer_decals_mark_fade_and_recycle` on the three backends (a
black disc on a lit white ground: 564 before, 48 under it, unchanged beside it; half faded halfway through its
fade; gone after it with the scene's instance count as before; a fifth decal into a capacity of four replaces the
first; a decal on a wall) and the demo's section 19 (its capture identical on the three backends). Not looked at
in motion; flicker against the surface at grazing angles and far away was not examined.

### Anisotropic GGX

Stage 12. `MaterialDesc::anisotropy` (0..1) and `anisotropyRotation` (radians), the model of
`KHR_materials_anisotropy`: the roughness along the direction is `mix(alpha, 1, anisotropy^2)`, across it `alpha`
(Burley's anisotropic GGX with the height-correlated Smith term). The direction is the vertex tangent (+u) turned by
the rotation toward the bitangent, so it needs vertex tangents (MikkTSpace from `quench_cook` or
`computeTangents`); `MaterialUniforms::shading` carries the strength and the rotation's cosine and sine. The same
lobe in the raster (`quenchDirectLight`, `QuenchSurface::anisotropy` and `anisotropyDirection`), in the ray hits
and in the path tracer, which samples the anisotropic visible normals. The sky's reflection, the traced reflections
and the area lights' LTC use a bent normal and the mean roughness instead (approximations). Test
`renderer_anisotropic_highlight_stretches`: a point light's highlight on brushed metal (roughness 0.3, anisotropy
0.8) is 6 x 6 pixels isotropic, 58 x 6 along the tangent and 6 x 57 turned by 90 degrees; the path tracer 58 x 6 and
6 x 58.

### Clear coat

For an alpha-blended coated sheet with a printed border, set `MaterialDesc::paneOpacity` to the clear
part's alpha at runtime. Zero preserves the existing shading. A value of 0.4 means alpha 0.4 is
absorbing glass, 0.7 is half covered with ink and 1 is solid print. Only the ink scatters diffuse
light. Raster compositing still uses the original alpha and the coat's reflection. The shadow rays
and maps retain the material's tint. The path tracer is independent of this setting.

`MaterialDesc::clearCoat` (0..1), `clearCoatRoughness` and `clearCoatReflectance` lay a clear layer over a material,
the model of `KHR_materials_clearcoat`: the lacquer of a painted hull or a car, the polished faces of a pane of
glass. The layer has a lobe of its own for the sun, the local lights, the lamps' images, the sky with its clouds, a
custom environment and the traced and screen-space reflections, by its own roughness. The material below shows through
it dimmed by what the layer reflects, and a dielectric body gives up its own specular as far as it is coated. The
coat follows the shading normal of the material. A cooked model brings its glTF's coat along
([Assets](assets.md#cooked-formats)).

```cpp
material.roughness = 0.45f;          // the paint
material.clearCoat = 1.0f;           // the lacquer over it
material.clearCoatRoughness = 0.05f; // a sharp image
```

- Reflections follow the layer: up to `reflectionRoughness` a coated surface traces (or marches) its image. A very
  smooth coat is traced as a mirror.
- **Panes.** On an alpha-blended material the opacity thins the material and not the layer's image, so a clear pane
  still shows the sky. `clearCoatReflectance` 0.08 stands for its two faces. With traced reflections the nearest
  coated blended surface of each pixel (coat over 0.05, `clearCoatRoughness` under `reflectionRoughness`) gets a
  mirror ray of its own (timed range `panes`): depth, normal and albedo of the panes are drawn into targets of their
  own first, on top of the opaque scene's depth. A second pane behind it reflects the sky only. `reflectionRange`
  bounds the panes too. Beyond 40 m their rays meet the solid leaves of the diffuse light ("Screen probes" below), as
  a tree in a far window is a few pixels. Without rays every pane reflects the sky cube.
- **One ray for four pixels of a pane, and more where it shows.** The panes' picture is first traced at half the size,
  through another pixel of each 2 x 2 in every frame. `rt_pane_fill_fs` takes each pixel's light from the samples
  around it that lie on its own pane. Where they differ by more than 0.015 of the exposed white once the pane's
  reflectance (Schlick's) has weighted them, or where none lies on it, the pixel gets a ray of its own: the edge of a
  bright cloud, a rail, a thin glint. Filling those in as well tore a glint along a windscreen into dashes.
- **What a pixel of a mirror shows.** A bent windscreen or a flared bow squeezes the world in one direction and draws it
  out in the other. `rt_reflect_fs` follows the rays of the pixels beside it to the same place, by the surface drawn
  there, and takes that piece of the world: the hit's textures at the level that fits it, the sea's waves filtered along
  its two sides, the finer ones as roughness.
- Not covered: the area lights' highlights in the layer and the hits of rays. The path tracer has the layer.
- A custom surface that fills a `QuenchSurface` itself sets `coat` (0 for none); starting from
  `quenchStandardSurface` or `(QuenchSurface)0` does it.

### Soft edges

`MaterialDesc::softness` lets an alpha-blended material fade out in front of what stands behind it, over that many
metres along the view. A veil of spray, mist or smoke that cuts through a wave, a wall or a deck then melts into it.
Without it the veil ends there in a hard line, and what remains of a curved sheet looks like a splinter.

```cpp
const MaterialId mist = scene.addMaterial({.baseColor = {0.9f, 0.9f, 0.9f, 0.4f},
                                           .blend = BlendMode::AlphaBlend,
                                           .softness = 0.3f}); // whole from 0.3 m in front of anything
```

- What stands behind is everything drawn before the transparent surfaces: the opaque scene and the scene's water with
  its waves. Two veils do not fade against each other.
- The standard surface does it by itself. A custom surface defines `QUENCH_SURFACE_SOFT` before it includes
  `quench/SurfaceEntries.hlsli`, or multiplies its opacity by `quenchClearance(i, metres)` itself where the distance
  depends on the place (the [bow spray](water.md#bow-spray) does). The material needs a `softness` above 0 either way.
- A frame with such a material in view copies its depth once into an `R32Float` target. Without one the edges stay hard.
  Shadows, ray hits and the path tracer take the material without the fade.
- Tests: `renderer_soft_edges` (a veil through a wall) and `renderer_water_meets_soft_edges` (a veil standing in water).

### Ray-traced shadows and ambient occlusion

[Water receives traced sun shadows](water.md#ray-traced-sun-shadows) in a separate pass on the displaced
waves. It shares the scene's acceleration structure and the sun's sampling settings.

The sun ray starts a quarter of a projected pixel off a solid surface, with a cap of 2 mm per metre
of view depth and a minimum for floating-point rounding at the world position. This keeps small casters
above the ray origin at high resolution or long focal lengths. At a secondary hit the offset follows
the triangle normal even on a surface with a normal map. For a sun with at least four rays and
no occlusion or local shadow rays, temporal filtering uses one spatial pass. This keeps small
shadows distinct. Cascaded maps keep their own texel-based offset.

`RenderSettings::sunShadows = SunShadows::RayTraced` and `ambientOcclusion = AmbientOcclusion::RayTraced` run where
`gpu::Caps::rayTracing` holds and the build has the ray query shaders (`cmake/QuenchDxc.cmake`): today the native
Metal backend (the default on Apple platforms since 2026-11-07) on a GPU with ray tracing: the Mac's M4 Pro and the
user's iPhone (stage 9's shadows and occlusion measured there on 2026-11-06: 8.0 ms GPU p50 at the native 1320 x
2868, over the 7.5 ms budget). Elsewhere the frame takes shadow maps and no occlusion (GTAO with
`screenSpaceFallbacks`, [below](#screen-space-ambient-occlusion)), with one log line that says why
(`Renderer::effects()` tells which runs). The default stays shadow maps, also on the native backend, until the user
has looked at them on the iPhone
([Roadmap](roadmap.md#stage-9-native-metal-backend-and-ray-tracing)).

- **Acceleration structures** (`src/render/RayTracing.cpp`, timed range `accel`): every instance that casts shadows is
  in the top level (instance mask 1: opaque and cut-out, 2: translucent). Not in it: an instance squashed into a
  plane, a line or a point (a scale of zero hides things so in many games), and, in frames without the path tracer,
  a see-through one that casts no shadow. An instance with `InstanceDesc::rayTraced = false` is in no frame's top
  level, and a mesh that only such instances use gets no bottom level, no copy in the hit tables and no hit textures.
  It is for what rays cannot meet as it is drawn: far trees whose quads a vertex shader spreads out of points of the
  mesh are points to the rays, yet cost the memory of all their triangles. Shadow maps still hold it, traced shadows
  do not. On an M4 Pro with macOS 27.2 a refit with a squashed instance lost the
  whole branch around it for single frames, and with it the shadows and the occlusion of everything there
  (`devlog/2026-12-22.md`). The top level is created refittable and
  refitted while the same bottom levels come in the same order (only transforms changed); it is built again when an
  instance comes or goes, a bottom level was replaced, and after 30 refits. One bottom level per mesh, built when a
  caster first uses it and kept with the mesh; the frame after the build (when its size is known) it is compacted
  into a copy of that size (`gpu::AccelerationStructurePass::queryCompactedSize`, `copyAndCompact`), once. A skinned
  instance within `shadowDistance` of the camera has a bottom level of its own over the skinning pass's output,
  refitted every frame and built again after 60 refits (the counts are staggered, so a crowd made in one frame does
  not rebuild in one frame); those are not compacted. A table per instance (`RayInstanceData`: offsets into a copy
  of the meshes' vertices and indices, the material's values and texture layers) lets the shaders read the surface
  at a hit: cut-out and translucent casters for the shadow rays, every instance for the hit passes (below).
  `render.renderer_ray_tracing_refit_and_compaction`: two boxes built (17536 bytes with the tables), compacted the
  next frame (16800), then the top level refitted; the refitted image against a fresh build mean 0.000.
- **Rays** (`prepass`, then `raytrace` with `rays` and `denoise` in it): the opaque surfaces' depth at the render size
  (cut-out ones discard where they are cut out), then `rt_shadow_fs` (`src/render/shaders/raytrace.hlsl`): per pixel
  the position from the depth and a normal from its neighbours' depths, `shadowRays` rays (1..8, default 2) over the
  sun's disc of `shadowSoftness` times `Environment::sunAngularRadius` (a Vogel disc, rotated per pixel and frame),
  and `occlusionRays` rays (default 2), cosine-weighted over the hemisphere, up to `occlusionRadius` (1 m): occlusion
  is `1 - occlusionStrength * mean(1 - distance / radius)`. A cut-out hit below its cutoff is passed through; a
  translucent one multiplies the light by its transmittance as the transmittance map does
  (`quenchTransmittanceOf`, each instance once per ray); translucent instances are not in the occlusion rays. The
  result is an `Rgba8Unorm` mask: rgb the sun's transmittance, alpha the occlusion. What faces away from the sun
  gets none of its light. Leaves that let light through (`QUENCH_SURFACE_BACKLIGHT`) then stay dark against the sun,
  where shadow maps light them: with `RenderSettings::backlightRange` (m from the eye, 0 by default) such pixels are
  traced too, from their far side. It costs their rays: set it as far as the leaves are drawn as leaves.
- **Rays only where the light can have changed.** With a soft sun, the temporal denoiser and no occlusion rays or
  traced local shadows beside it, `rt_sun_mask_fs` goes first. The sky and what faces away from the sun get their
  value without a ray. A pixel whose filtered history is the same all around it, within 7 pixels, traces in one block
  of 2 x 2 out of four and leaves a hole (alpha 0) in the others, which the temporal filter fills from the history.
  The mask is a depth target, and the ray pipeline tests against it: a shader that can trace is slow to start even
  where it returns at once. A cut, a new history and hard shadows trace every pixel.
- **Shadow textures**. Sun, local shadow and occlusion queries bind the first eight distinct caster
  masks at their original resolution. Additional masks use the base-color hit array (256 × 256,
  up to 64 layers shared with other color textures). Cut-out and translucent textures get priority
  over opaque colors when the array fills. With hit shading, the remaining color budget goes
  first to base maps of objects in the view within twelve bounding radii of the camera.
  This helps late-loading foreground models keep their paint in reflections.
  Reflections alone use the hit arrays without preparing
  the direct shadow bindings. The cut-out test checks both halves of a sixteenth mask while toggling
  ray-traced reflections.
- **Denoise**: `RayDenoiser::Temporal` (the default since stage 11) or `Spatial` (below, "Denoising"). Hard shadows
  without occlusion skip the sun's filter with either denoiser (its history starts again when they turn soft); the
  temporal filter cost about 0.8 ms at 1080p on the M4 Pro there before (docs/performance.md).
- **Shading**: surfaces read the mask at their pixel (`quenchRayMask`, fragment texture and sampler 6 of
  `Surface.hlsli`; `FrameUniforms::options.w`: bit 1 sun, bit 2 occlusion): the sun's direct light is multiplied by
  its rgb, the ambient occlusion by its alpha. Game surfaces built on `Surface.hlsli` get both without changes.
- **Tests** (`render_metal_native.*`, 960 x 540 or smaller targets): the same scene with rays and with maps, hard
  shadows (`renderer_ray_traced_shadows_match_shadow_maps`): 317 shadowed and 598 lit pixels in both, images mean
  0.93 apart (1.56 % of the pixels over 16 levels: the maps' filtered edges); after the caster moves, the shadow moves
  and no bottom level is built again. Cut-out fence: mean 2.42, 2.61 %; translucent glass at opacity 0.5, the light
  behind it: grey 0.504 (maps 0.497), red 0.504 / 0.280 / 0.280 (maps 0.497 / 0.280 / 0.280). A skinned caster: the
  first frame builds 2 bottom levels, the next ones refit 1, and the shadow has the posed hole. Occlusion: 0.822 of
  the open ground's light next to a box, 1.000 away from it and on its top.

### Ray-traced lighting

Stage 11. Each effect is a setting with a fallback chosen by `gpu::Caps` (the same needs as ray-traced shadows), off
by default until measured on the iPhone, and each runs from the prepass at the render size:

- **G-buffer and hits.** With reflections, indirect light or the denoising upscaler the prepass also writes the
  shading normal and roughness (`Rgba16Float`) and the albedo and metallic (`Rgba8Unorm`) of the opaque surfaces, from
  the surface's `surface_gbuffer_fs` (`SurfaceDesc::gbufferShader`; without it the standard surface's material values
  and maps). A ray that hits reads the instance's triangle and material from the tables (`RayHit.hlsli`): the
  interpolated normal and uv, the base color, metallic-roughness, normal and emissive textures as layers of two
  256 x 256 texture arrays (every material texture once, scaled down, at most `rayHitTextures` layers; with mip levels
  since 2026-12-11, which the rays to a water's floor and those of mirrors read: every other ray reads level 0), and
  shades it with the standard surface's BRDF: the emissive light, the sun with a shadow ray, the local lights without
  shadow rays, and the probe grid or the sky's ambient light. Its albedo, roughness, metallic, normal, emissive and
  anisotropy are the standard surface's from the material's values, or, for a surface whose hits are in the game's
  `quench_add_ray_hits()` set (since 2026-11-07, 0.11.0; "Surface shaders" below), its own function's. The
  normal map (texture 2) is read in the raster's frame (`quenchNormalFromMap`: the vertex tangent made perpendicular
  to the interpolated normal of the side the ray hit, the bitangent's sign turned by a mirroring transform); a mapped
  normal that faces away from the ray's origin is dropped for the interpolated one. Since 2026-11-07 (0.10.0)
  the tracing passes (reflections, indirect light, probe rays, the path tracer) have a variant whose hits read
  normal maps (`raylight.hlsl`'s `_maps` entries, `QUENCH_RT_NORMAL_MAPS`), used in frames where an instance in the
  top level has one: the tangent frame cost the path tracer 0.2 to 0.5 ms (2 to 4 %) on the M4 Pro even in a scene
  without normal maps. Test `renderer_ray_hits_read_normal_maps`: a wall whose map turns its normal toward the sun
  is 4.07 times as bright as a plain one in the raster, 3.99 times in its mirror image (traced reflections) and
  3.80 times in the path tracer (1.00 and 0.97 without maps in the hits; 0.71 with the bitangent's sign flipped).
- **Local light shadows** (`localLightShadows`, 0..4, default 0): the nearest point and spot lights with
  `castsShadows` get one shadow ray per pixel each toward a random point of their sphere (`LightDesc::sourceRadius`,
  0: hard), cut-out and translucent casters as for the sun; the result is one channel per light of a second mask,
  filtered like the sun's (fragment sampler 9, `options.w` bit 4). Without ray tracing they are unshadowed, or since
  2026-11-07 they take shadow maps where `localShadowMapSize` is set (point and spot lights since 0.10.0, area
  lights after it; below, "Local light shadow maps"). The channels go to the lights in order of distance each frame: a light that
  takes a channel another light (or none) had starts from that channel's history, counted in
  `RenderStats::localShadowChanges` (in the demo's moving tunnel 4 to 10 times in 34 s, without a visible trace:
  [Performance](performance.md#the-tunnel-in-motion)). Test `renderer_ray_traced_local_light_shadows`: behind a box
  0, in the open 552 (unshadowed 552 in both); no change while the light keeps its channel, one when the shadows
  come back.
- **Reflections** (`Reflections::RayTraced`, default `Sky`): one ray per pixel along a GGX visible-normal sample of
  the pixel's roughness up to `reflectionRoughness` (0.5), faded into the sky's reflection above it; the hit is
  shaded as above, a miss sees the sky. The surface takes it in place of the sky's reflection (sampler 7, bit 8).
  `reflectionRange` in metres (default 0, unlimited) bounds it by the distance from the eye, with a fade to the sky's
  reflection over the outer fifth. A depth mask (`rt_mirror_mask_fs`) lets the tracing shader start only on pixels
  that mirror something: on an M4 Pro a shader that can trace took about 0.4 ms at 1080p to return at once
  everywhere. With the temporal denoiser every other block of 2 x 2 pixels that are not metal waits for the next
  frame and takes its image from the history, clamped to its neighbours. Timed range `mirror_rays` in `reflections`.
  Without ray tracing the sky's reflection, or since 2026-11-07 screen-space reflections with
  `screenSpaceFallbacks` ([below](#screen-space-reflections)). Test `renderer_ray_traced_reflections`: a mirror floor shows an emissive box's red texture where the sky's
  reflection was (247 7 14 against 66 105 198), with one material texture in the hit arrays.
- **A bounded water's floor** (`RenderSettings::waterRefraction = WaterRefraction::RayTraced`, default `Screen`;
  2026-12-11): one ray per pixel of a water with an end, bent by flat water at its level, its hit shaded as above
  with textures at the mip level of the ray's footprint (`rtHitFootprint`), into a target with mip levels that the
  water's shader reads in place of the frame's image (`rt_water_fs`, timed range `water_rays`; `docs/water.md`,
  "The floor by rays"). Alone it makes the frame build the acceleration structures, but not one that traces rays
  for its light: the lamps' images get no shadow rays for it.
- **Probe grid** (`IndirectLight::Probes`): 16 x 8 x 16 probes `probeSpacing` apart (2 m) at the cell centers of a
  grid around `View::probeCenter` (default the camera). Its axes follow `View::indirectFrame` if supplied,
  or the world axes. A top-down camera can centre the grid on the point it looks at.
  Every frame each probe traces 64 rays (a spherical Fibonacci set turned per frame), and two passes blend them into
  its octahedral irradiance map (8 x 8 texels with the border, stored as irradiance / pi) and distance map (16 x 16,
  mean and mean square), so light does not leak through walls (DDGI: Majercik et al. 2019). Hits are lit by the
  previous frame's grid, so light bounces once more per frame. The grid scrolls with the camera without copying:
  probes that stay keep their history, new ones start from their first frame. Surfaces read it with trilinear
  weights, visibility and a normal bias (`quench/Probes.hlsli`, samplers 10 and 11, bit 32) in place of
  `Environment::skyAmbient` and `groundAmbient`; beyond the grid they fade to them.
- **Glass in diffuse light.** Grid probes, screen probes and per-pixel indirect rays take the tint and opacity of the
  nearest translucent shadow caster on the way to a surface, the water or the sky. Each ray applies
  `quenchTransmittanceOf` once, even through a sheet with two faces. This approximation ignores further panes along
  the same ray. A pane behind the surface has no effect. The ray keeps the distance to the surface for the probe
  grid's visibility test. See `renderer_diffuse_light_through_glass`.
- **Lamps in the indirect light** (2026-12-10; `rtShadeIndirect` in `RayHit.hlsli`): the rays of the indirect light
  (the probe rays, the per-pixel rays) take nothing from a lamp's own mesh, a hit within twice the `sourceRadius` of
  a point or spot light: neither its glow nor that light's own light on it. The light stands for the lamp and lights
  the surfaces itself. Its glass or lens, centimetres from the light's centre, took thousands of times the light of a
  surface a metre away, and a probe ray that met a small lens (one frame in many) brought that in as one clipped
  sample of 64 (`kMaxRayRadiance`) that the probe held for seconds: in Serein Baths at night a daybed and the floor
  next to the pool, whose lamps' lenses the probe rays see through the water, lit up by 5 % at once and faded over
  three seconds. Reflection rays still show a lamp as it is drawn. A glow with no light in it (a sign, a screen) is
  kept. Test `renderer_indirect_light_leaves_a_lamp_to_its_light` (native backend): the ground in front of a white
  panel with a point light of a 0.3 m source radius 0.12 m in front of it reads 0.0894 with the panel, with the panel
  glowing and without it, with the grid and with traced indirect light; without the rule 0.168 and 0.155 (0.176 and
  0.168 glowing).
- **Probe updates in turns** (`RenderSettings::probeUpdatePeriod`, 1, 2, 4 or 8, default 1; 0.10.0): the grid
  traces 1 / n of its probes per frame, each probe once in n frames, for phones where the grid's 2048 probes cost
  about 3 ms at any render scale. A probe's turn is a sub-lattice of the grid (2 turns a 3D checkerboard, 8 every
  other probe along each axis), so every frame's probes are spread evenly; the probe ray target's rows are ordered by
  turn and a frame traces one band of them (a scissor). The irradiance and distance passes still run over every
  probe: the others keep their values. The hysteresis stays 0.97 per update (0.95 for a grid that moves with
  `View::indirectFrame`), so light follows a change n times more slowly in frames. Validity is the irradiance alpha:
  a probe that comes into a scrolling grid and is not in this frame's turn gets alpha 0 and is left out of the shading
  (`Probes.hlsli` multiplies its weight by the alpha) until it is traced, instead of showing the light of the cell its
  slot held before or black; a grid that moves by more than
  a cell along an axis (a jump) traces every probe that frame, as a restart does. `RenderStats::probes` is the probes
  traced this frame (2048 / n). With n = 1 the frame is the one before, bit for bit (the demo's ray tracing and
  tunnel captures, mean difference 0.0000). Test `renderer_probe_grid_updates_in_turns` (native backend): a tile lit
  only by the grid (from a sunlit wall, in a black roof's shadow) holds its light in turns (within 5 %), gets
  halfway to the light of a doubled or halved sun in 18, 38, 68 and 156 frames with 1, 2, 4 and 8 turns (about n
  times 18), keeps its light in the frame a grid scroll brings new probes next to it in every turn (at least 0.2627
  against 0.2637 before; with the new probes taken as black 0.1259), and is lit at once after a jump (2048 probes
  traced).
- **Probe cascades** (`RenderSettings::probeCascades`, 1 to `kMaxProbeCascades` = 4, default 1; 2026-11-07): grids
  of the same 16 x 8 x 16 probes around the same point, each twice the spacing of the one before, so the probes are
  dense near `View::probeCenter` and the grid reaches far (three cascades from 1 m cover 64 x 32 x 64 m). Each
  cascade has its own rows of the atlases and of the probe ray target, scrolls on its own and is traced in the same
  turns. Each grid snaps to the nearest cell boundary. Shading measures distance to the continuous footprint
  around the requested centre (`FrameUniforms::probeCenter`, in the probes' frame). This keeps the transition
  in place when a row of probes scrolls. A finer cascade blends into the next from two cells to one cell
  inside its footprint, where the complete set of eight neighbours is still available. A cascade without valid
  samples passes the point to the next one. The outermost grid fades to sky ambient across its last cell.
  Allow room for that cell and the sampling bias when choosing a spacing for a moving subject.
  Sampling bias and distance cap double with spacing. A single cascade skips the cascade loop.
  `RenderStats::probes` counts all traced probes across cascades.
- **Probe relocation** (`probeRelocation`, default off; 2026-11-07): each traced probe moves inside its cell out of
  geometry (Majercik et al. 2021, "Scaling Probe-Based Real-Time Dynamic Global Illumination for Production"): a
  probe whose rays see more than a quarter back faces is inside and moves through the nearest one, a probe nearer than
  0.2 spacings to a surface moves away from it by half of what is missing, otherwise it moves back toward the middle
  of its cell by 5 % of the way per update; a move that would take it further than 0.45 spacings from the middle is
  not made. In a gap narrower than 0.4 spacings the probe settles in the middle between the two sides. Before
  2026-12-23 it was pushed all the way off one side and then off the other, update after update, and the light around
  it came and went for good (seen in a boat's cabin with probes 0.55 m apart). A probe data pass
  (`rt_probe_data_fs`, a texel per probe, before the irradiance and distance passes) keeps each probe's offset and state; the irradiance
  atlas gets a copy of it in rows below its tiles, which the shading and the next frame's rays read (the rays start
  from the moved probe, the shading weighs the probe where it is). New probes and a restart start from the middle.
- **Probe classification** (`probeClassification`, default off; 2026-11-07): a probe whose rays have hit no front
  face within 1.5 spacings of its cell's middle (along every axis), or that is inside geometry, for 8 updates in a
  row is left out: it traces only every fourth ray (to notice a surface coming near), its irradiance alpha is 0 so it
  lights nothing, and its distance map is the cap; a quarter-traced probe that finds a surface traces fully again from
  the next update, its first update from its quarter of the rays. Probes in open air above a scene and inside walls
  are left out. `RenderStats::probes` still counts them as traced.
- **Tests** (native backend): `renderer_probe_cascades`: the tile strip of the turns test, 12 m from the grid's
  center, is outside a 1 m grid (0.0334, its direct light without the grid also 0.0334) and lit by the second, 2 m
  cascade (0.2826); near the center 2 cascades give 0.3552 against 0.3556 with one, 2 cascades in 4 turns hold within
  5 % (1024 probes traced), and classification changes it by 0.5 % (0.3568), 3 cascades with classification far away
  by 2.8 % (0.2747). The existing probe tests give the numbers they gave before these options. `renderer_probe_relocation`: two corridors 0.8 m wide between grey walls 0.9 m thick, their white
  floors in the walls' shadow and lit only by the other wall's sunlit face; the 1 m grid puts corridor A's probes in
  the walls and the ground, corridor B's in its middle. A's floor is 0.0000 without relocation and 0.2380 with it, B's
  0.2716; with classification on top A 0.2431 (the means of 8 frames after 250).
- **Diffuse gather.** With `IndirectLight::ScreenSpace`, a nearby wall or screen can colour a diffuse surface
  even on a GPU without ray tracing. The default stays `Sky`. Select `IndirectLight::Hybrid` to combine the gather
  with the probe grid for light outside the image. Hybrid uses the available part if only one is supported,
  or Sky if neither is supported. Check `Renderer::effects().indirectLight` and `Renderer::fallbacks()`.
  The screen path needs sampled depth, HDR history and two half-float colour attachments.

  ```cpp
  settings.indirectLight = quench::render::IndirectLight::Hybrid;
  settings.screenBounceRadius = 2.2f;
  settings.indirectRange = 24.f;
  settings.probeSpacing = .55f;
  settings.probeRelocation = true;
  settings.probeClassification = true;
  settings.probeUpdatePeriod = 4;
  renderer.setSettings(settings);
  // For an eye in a moving cabin, pass the same rigid local-to-world frame on every render.
  view.indirectFrame = cabinToWorld;
  view.probeCenter = glm::vec3(cabinToWorld * glm::vec4(localCenter, 1));
  ```

  `screenBounceRadius` in metres (0.1 to 10, default 2.2) is the distance from a receiver to the furthest
  sampled surface. `indirectRange` in metres (default 0, unlimited) is the distance from the eye. The outer
  fifth of that range blends back to the sky ambient. The renderer can omit distant meshes from the extra
  depth and ray scene builds only if no other effect needs them. Use a range large enough to include the room
  and its occluders. Small ranges can miss distant shadowing and light sources.

  `screenSpaceRange` in metres (default 0, unlimited) separately bounds GTAO and screen-space reflections.
  It fades receivers and reflected hits over the outer quarter. For example, 64 m preserves both effects to
  48 m and then returns smoothly to the environment response. The extra depth pass keeps a guard band for
  occluders and takes the union of the effects' ranges. A full-range client, a shared Hi-Z pyramid, a
  temporal ray pass or a denoised upscale keeps that pass complete. The colour draws, shadow casters, probe
  rays and water reflections are independent. Compare the furthest visible contact shadows and mirrors in a
  moving view before opting into a finite range.

  Each half-resolution sample sweeps two slices in both directions. Each step covers a finite interval
  ([visibility bitmask](https://arxiv.org/abs/2301.11376)). Its bits represent equal projected area in that
  slice. Only directions not already covered contribute. Depth and orientation at a hit decide whether
  to reuse its previous HDR radiance. The gather stores reflected light and the fraction of the hemisphere it
  replaced. A temporal filter rejects unrelated receivers before interpolation. A depth-, plane- and normal-aware
  reconstruction passes this result to opaque shading through the per-pixel indirect binding (bit 128). Screen
  AO and the covered fraction overlap. Applying both in full would count the contact shadow twice. Hybrid
  retains some probe light even at a valid screen hit to reduce the transition as objects leave the image.

  With no `indirectFrame`, the grid stays world aligned. A rigid matrix (unit orthogonal axes and translation,
  no scale or shear) moves the Hybrid grid, probe directions and offsets, and screen history together.
  `probeCenter` stays in world coordinates. Use `View::cut` for discontinuities. The first frame after a cut
  warms history, so `stats().screenIndirect` is false then. The image history assumes one reference frame at
  a time. Independent motion, thin geometry, hidden objects and sharp highlights can cause errors. The screen
  path only sees the visible surfaces of the previous image. Probes see the tracing scene and can lag changes
  by several frames. This is diffuse light. Specular reflections and direct shadows remain separate settings.
  For an orbit or a head turn, keep `probeCenter` on the subject in world space even if the camera target moves.
  See `renderer_diffuse_gather`, `renderer_hybrid_offscreen` and `renderer_hybrid_edge` for colour transfer,
  motion, range, cuts and a grid scroll across a uniformly lit surface.
- **Per-pixel indirect light** (`IndirectLight::RayTraced`): one cosine-weighted ray per pixel, its hit lit as above
  with the probe grid (which runs too); contact detail the grid is too coarse for (sampler 8, bit 16).
- **Screen probes** (`IndirectLight::Gather`): the final gather for scenes with plants, rooms and boats, after the
  screen probes of Lumen ([Wright et al., "Radiance Caching for Real-Time Global Illumination", SIGGRAPH
  2021](https://advances.realtimerendering.com/s2021/index.html)), much reduced.

  ```cpp
  settings.indirectLight = quench::render::IndirectLight::Gather;
  settings.indirectRange = 50.f; // metres from the eye, 0: everywhere
  settings.probeSpacing = 2.f;   // the grid that lights what the probes' rays hit
  settings.reflections = quench::render::Reflections::RayTraced;
  ```

  Every 8 x 8 pixels of the opaque surfaces have a probe on one of their pixels, another one in every frame. It
  sends 9 rays: over the surface, or all around from a leaf (a surface with `QUENCH_SURFACE_BACKLIGHT` and a
  `surface_gbuffer_fs`). That is one ray per 7 pixels, about 290,000 at 1080p (`RenderStats::gatherRays`). Where a ray hits
  something that the screen showed in the last frame, it takes the light from that image, with every bounce and
  shadow in it. A ray through tinted glass skips that image because it may already include the tint.
  Hits without a usable image take the sun by a shadow ray, the local lights and the indirect light from the probe
  grid. The grid runs beside the probes and also lights the transparent surfaces.

  A probe keeps the light per colour channel as a mean and a direction, not as one value. So it shades normal maps,
  comes through a leaf from behind (`QUENCH_SURFACE_BACKLIGHT`), and gives rough reflections their share of the
  sky. Its light is averaged with that of like probes around it and over up to 32 frames. Then every pixel takes what
  its own surface gets from the four probes around it, by plane and normal. Where none fits (a narrow
  strip along a seam, the edge of a panel) it asks the sixteen around it: first those on the same surface, then what
  stands within some 20 cm, whichever way it is turned. Only what has none of them (a thin stem) asks two probes of
  the grid at random. Timed ranges `gather` with `gather_rays` and `gather_resolve` in it. Sources:
  `RayTracing::gatherLight`, `src/render/shaders/gather.hlsl`, `rt_gather_fs` in `raylight.hlsl`, `quench/Gather.hlsli`.

  - *During a turn.* Newly visible opaque surfaces have too few rays to give even light. For the first 12
    frames of a probe's history, `gather_spatial_fs` averages its colour and direction over a 5 × 5 neighbourhood.
    Samples start three tiles apart and move to two after the third frame. Both tangent planes, the normals and
    the contrast in mean light limit how far it reaches across a surface. The weight falls to zero by frame 13.
    The pass reuses the projection atlas for the pixel resolve. The probe history keeps its original footprint.
    Leaf lighting, water visibility and the ray count stay the same.
  - *Steady light.* A probe stands on another pixel in every frame. So its past is the mean of all the last frame's
    probes near its place, not of the nearest one alone, and every pixel also keeps the mean of its own light over up
    to 12 frames. Light that changes for good comes through sooner: a probe also keeps the mean of its last 6 frames
    and shortens the long one when the two differ by more than the noise of its rays, and a pixel shortens its mean to
    2 frames where the brightness changes by more than about half.
  - *Water in the sun.* A ray that ends on the sea remembers whether the sun shines there. The probes keep that share
    of their rays beside the light, and what the waves throw back
    ([Water](water.md#the-light-the-waves-throw-back)) comes only from water that the surface sees and the sun
    reaches: none inside a hull.
  - *Hulls among the waves.* Close to the camera rays meet the water at the height it has there, not at the sea's level
    ([Water](water.md#the-water-as-rays-meet-it)).
  - *Range.* `indirectRange` bounds the probes and their prepass. The outer fifth fades to the ambient light. The
    probe grid's rays keep the whole scene. The rays reach 120 m.
  - *Occlusion.* The probes see what stands farther than some decimetres themselves. The frame's ambient occlusion
    then reaches at most 0.5 m and enters at 0.6 of its strength.
  - *Baked shade.* A crown whose leaves carry a baked share of the sky would be darkened twice. Put that share
    through `quenchBakedShade(share, i.world)` in the surface function, and into `QuenchSurface::occlusion`: it is
    the bake where nothing else knows the surroundings and mostly gives way where the probes do.
  - *Solid leaves.* A ray through a crown would ask the texture of every leaf it meets, which took most of the
    rays' time. For the rays of the diffuse light a compute pass (`rthin.hlsl`) shrinks each cut-out triangle
    around the middle of what its texture covers and builds an opaque bottom level of its own from them, once per
    mesh. A crown stops as much light as before, in the same places. Reflections and shadows keep the textures.
  - *Light through leaves.* A hit on a leaf from the shaded side takes the light that comes through it, here, in
    the grid's rays and in the path tracer. Before, rays saw the lower side of a sunlit crown as black.
  - *Small things.* In frames whose rays bring only light and reflections, an object whose radius is under 1.2 % of
    its distance stays out of the top level (a tussock 200 m away).
  - *Fallback.* Without ray tracing or motion vectors `ScreenSpace`, else `Sky`. Moving a camera fast reveals
    surfaces whose probes have few frames: they start from a wider average, softer but not noisy.
- **Tests.** `renderer_indirect_light_bounces`: the ground next to a red wall turns red with the grid and the
  per-pixel rays (red over green 1.287 and 1.324, sky light 1.000; far from the wall 1.072, 1.023).
  `renderer_indirect_light_furnace`: under a uniform sky of radiance 1 with ambient 1, an open floor of albedo 0.8
  reads 0.823 with the sky's light, 0.806 with the grid and 0.823 with the per-pixel rays; a sphere on it 0.823,
  0.772 and 0.803 (it also sees the darker floor). So the grid has the scale of the ambient values. A scene lit by the
  grid under the daylight palette (`render::daylightFor`) is brighter than with its `skyAmbient`, because the drawn
  sky, with the glow around the sun, carries more light than that stylized value; the path tracer agrees with the
  grid there (the demo's ray tracing section, looked at).

Every hit's radiance is clipped at 64 (a rare bright hit would stay as a speck in the denoiser's history). The
passes' GPU costs at 1080p are in [Performance](performance.md#measurements).

### Local light shadow maps

Set `RenderSettings::localShadowMapsOnly` to use these maps even on hardware that can trace
rays. This choice applies to local lights only. Without a map size or a sampleable depth
array the lights stay unshadowed. The default is false and lets the renderer prefer rays.

Since 2026-11-07 (0.10.0; area lights since the same day, 0.11.0). Where `localLightShadows` cannot be ray
traced (SDL GPU, the default off Apple platforms, and the native backend without `gpu::Caps::rayTracing`),
`RenderSettings::localShadowMapSize` (0, the default: off; else 64..4096 texels per side) gives the same lights
shadow maps: the nearest `localLightShadows` (at most 4) point, spot and area lights with `castsShadows`, chosen as
for the rays. `ActiveEffects::localShadowMaps` is that count; `RenderStats::localShadowLights`, `localShadowMaps`,
`localShadowInstances` and `localShadowDraws` say what a frame drew.

- **Maps.** One layer of a depth texture array (the cascades' format, standard depth) per map: a spot light whose
  outer cone is under 60 degrees takes one perspective map over its cone, a wider spot and a point light six, the
  faces of a cube (+x, -x, +y, -y, +z, -z), each 3 texels wider than 90 degrees so that the filter does not read
  past a face's edge. Near plane: the light's `sourceRadius`, at least 1 % of its range; far plane: the range. The
  array is made for the frame's count of maps (at most 24) and kept while that count and the size hold: the demo's
  two lamps at 512 are 7 layers, 7 MB with `Depth32Float`. An area light takes a cube of maps in its own frame (x
  its tangent, y its normal, for a tube a direction across its axis): the point light's faces and up vectors in
  that frame, five for a one-sided rect or disk (none looks behind it); far plane the range plus the shape's radius,
  near plane 1 % of it (`QUENCH_AREA_SHADOW_NEAR`); `LocalLight::cone.w` is its first layer + 1. The tunnel's four
  nearest lamps at 512 are 21 layers, 21 MB.
- **Casters** (timed range `local_shadows`, after the cascades): every instance with `castsShadows` whose bounds meet
  a map's frustum, drawn with the cascades' depth bias. The rasterizer clips to the local map's near plane even
  where the cascades use depth clamp. This keeps hardware inside the lamp from covering the map. Cut-out casters keep their holes
  (`surface_shadow_fs`), translucent ones are dithered into the depth (no transmittance map for local lights),
  skinned instances are posed. Game passes of `PassStage::Shadow` draw into the cascades only.
- **Lookup.** `surface_local_shadows_fs` (`SurfaceDesc::localShadowFragmentShader`: `surface_fs` with
  `QUENCH_SURFACE_LOCAL_SHADOWS` 1) reads each mapped light's map once per pixel before the light loop
  (`quenchLocalShadows` in `Surface.hlsli`, `quenchLocalShadow` in `Shadows.hlsli`): a normal offset of 0.15 to 1.5 texels at its
  depth, scaled by the sine of the incidence angle with a 0.1 floor. This keeps the receiver close to low
  casters under a high lamp. Kilometres from the origin the offset also covers the rounding of world positions, which the
  map's depth magnifies, up to the same 1.5 texels (`render.renderer_local_shadows_far_from_origin`). Four adjacent 2 x 2 gathers cover a 4 x 4 square. A smooth separable kernel
  weights all sixteen comparisons by distance to their texel centres, so a narrow caster stays darkest on
  its axis throughout a texel crossing. The result goes into the light's
  channel as the traced shadows have (`LocalLight::cone.y`; `shape`: x the first layer + 1, y the spot map's
  tangent of half its angle or 0 for six maps, z the near plane). Fragment texture and sampler 13,
  `FrameUniforms::localShadows` (texels, their inverse, the normal offset, the cube faces' tangent). The renderer
  draws with that variant in frames with maps only, so other frames pay nothing for it (4 sections measured within
  0.5 % of before on the native backend, [Performance](performance.md#local-light-shadow-maps)); a surface without
  it leaves its local lights unshadowed in those frames. The standard surface and the demo's checker have it.
- **In screen space where an area light has maps.** Their soft filter is too costly per surface fragment (the
  tunnel's four lamps took about 7.6 ms more of a 1080p frame on the M4 Pro read that way, 1.4 ms in the screen
  pass), so in such frames every map is read once per 2 x 2 pixels (`ScreenSpace::resolveLocalShadows`,
  `src/render/shaders/localshadow.hlsl`): a depth prepass of its own (as GTAO's, timed range `prepass`), then
  `local_shadow_fs` at the top-left pixel of each block, at its depth's position with its normal from the depth,
  writes every mapped light's shadow into its channel, and `local_shadow_blur_fs` averages the 3 x 3 texels around
  each pixel's own at full resolution (weighted by how well their depth continues the pixel's and by distance) into
  an `Rgba8Unorm` target (timed range `local_filter`). Opaque surfaces read it as they read traced local shadows
  (sampler 9, `options.w` bit 4) with their usual variants; transparent ones are drawn with
  `surface_local_shadows_fs`, which reads the point and spot lights' maps and leaves area lights unshadowed. Without
  the screen-space pipelines the frame's local lights stay unshadowed.
- **Area lights' penumbra** (`quenchAreaShadow` in `Shadows.hlsli`): percentage-closer soft shadows (Fernando 2005)
  with the shape's own points as the kernel. A search of 8 `Gather` taps over the region where blockers of the
  shape's light could be (from P's own direction outward, quadratically, within about 37 degrees of it) finds the
  blockers' mean depth d (none: lit; all: shadowed); then 8 bilinear taps toward points of the shape (uniform over a
  rect's or disk's area, over the half of a tube that faces P) seen through a blocker at d say which of them P sees.
  Depths are measured from the shape's plane (a tube's axis), so a tap toward point p runs along q + p (z_R / d - 1),
  exact for one flat blocker parallel to the shape. Each point counts with its diffuse light at P (the cosines at
  both ends over the squared distance; the ratio of Heitz et al. 2018), so the far ends of the tunnel's 25 m floor
  strips add little to a wall's shadow. A tap's reference depth is where its direction meets P's plane (no acne on
  slanted receivers); the taps turn per pixel by interleaved gradient noise, per frame under TAA, and the blur
  evens that out.
- **Cost** on the M4 Pro at 1080p (SDL GPU's Metal driver, offscreen): the demo's ray tracing section's two lamps (a
  point light and a spot light, 7 maps) add 0.3 to 0.4 ms to the frame and about 0.1 ms of CPU time; the map size
  barely matters (256 to 1024). The tunnel's four nearest lamps (two floor strips, a ceiling square, a tube: 21 maps
  at 512), on the native backend with its rays switched off in a local build (offscreen, 1920 x 1080 output): 0.92 ms
  of GPU time more per frame at the section's 0.67 render scale (maps 0.23, prepass 0.02, screen pass 0.70 ms;
  `hdr` unchanged), 1.7 ms at the full size (maps 0.37, screen pass 1.38 ms)
  ([Performance](performance.md#area-light-shadow-maps)).
- **Test** `renderer_local_light_shadow_maps` (SDL GPU's Metal driver and Vulkan through MoltenVK; on the Mac's native
  backend the same scene with traced shadows): a point light and a spot light over small casters; behind them 0
  where the open ground has 411, 687 (under a plate, the -y face), 381 and 375; lit points beside them as without
  shadows; nine open ground points, among them the edge of two cube faces and the corner of three, 0 apart from the
  unshadowed image (no acne, no seams). One light with shadows takes the nearer spot light's one map; size 0 leaves
  them unshadowed and says so in `fallbacks()`. `renderer_area_light_shadow_maps` (the same backends; the native
  backend traces the same scene): a 1 m rect light 3 m over a box 1.5 m up (five maps) leaves 0.007 of its light
  under the box (traced 0.000) and 0.393 1.3 m beside it (traced 0.326; a flat blocker there lets about 40 % through),
  six open ground points within 0.025 of the unshadowed image (traced 0.021); a 1 m tube standing beside a post
  (six maps) leaves 0.051 behind the post (traced 0.089) and 1.000 beside it; a spot light next to a rect with maps
  (the screen pass) leaves 0.085 behind the post and 1.000 beside it.
- **Limits.** Point and spot lights' shadows are as hard as the 4 x 4 filter (`sourceRadius` does not soften them
  as it does the rays); a caster closer to the light than the near plane is lost; in `surface_shadow_fs` drawn into
  these maps `QuenchSurfaceInput::view` still points toward the sun. An area light's penumbra is an estimate: one
  mean blocker depth per pixel (blockers at different depths blend), the maps see the casters from the shape's
  center only (a long light's shadows of casters near its ends are approximate), and the blur softens contact edges
  by about a pixel; transparent surfaces get no area light shadows.

### Screen-space ambient occlusion

Since 2026-11-07 (0.10.0). `AmbientOcclusion::ScreenSpace`, or `AmbientOcclusion::RayTraced`
with `RenderSettings::screenSpaceFallbacks` (off by default) where the rays are not available (SDL GPU, the
default off Apple platforms, and the native backend without `gpu::Caps::rayTracing`): GTAO from the depth of the
opaque surfaces. It needs a sampleable depth and `Rg16Float` and `Rgba16Float` targets; else none, with a line in
`fallbacks()`.
Where the device traces, `RayTraced` stays traced; `ScreenSpace` set by the game runs GTAO there too.
`RenderStats::screenOcclusion` says whether it ran, `screenPrepassDraws` the draws of its own prepass.

- **Depth.** Where something is traced, the ray tracing prepass's depth; else a depth-only prepass of its own (the
  opaque batches with the prepass pipelines, cut-out holes kept; timed range `prepass`).
- **GTAO** (`ss_gtao_fs` in `src/render/shaders/screenspace.hlsl`, timed range `gtao`): adapted from XeGTAO's main
  pass (MIT, Intel; GameTechDev/XeGTAO `a5b1686`; Jimenez et al. 2016, "Practical Real-Time Strategies for Accurate
  Indirect Occlusion"), at half resolution (the top-left pixel of every 2 x 2 block, as Ashfall's screen-space
  effects): `occlusionRays` slices per pixel (1..8, default 2), each with 4 steps to either side, out to
  `occlusionRadius` times XeGTAO's 1.457 and at most 20 % of the render height on the screen (no depth MIP chain:
  far samples would only miss the cache), XeGTAO's falloff and final power 2.2, normals from the depth, positions
  along camera rays (`ScreenSpaceUniforms`, camera-relative). The noise is a 4 x 4 tile that changes every frame,
  with or without TAA. The term and its depth go into an `Rg16Float` target.
- **Accumulation over frames** (`ss_gtao_temporal_fs`, half resolution, since 2026-11-10): 4 steps to either side
  over a radius of up to 20 % of the screen leave one frame's term blotchy, and neither the blur nor TAA took that
  out (the blotches crawled on evenly lit surfaces). The term is blended into a history of up to 16 frames (two
  `Rgba16Float` targets in turn: the term, its depth, the history's length). A texel finds its surface in the
  history where the motion vectors put it, in a frame that has them (those of the traced effects, without the TAA
  jitter), also where it moves with the camera. In other frames the scene is taken as still, and the camera's motion
  alone counts (the two frames' view-projections without the jitter, so a still camera reads each texel's own
  history). It takes the four texels around that point, weighted bilinearly and by their depth (tolerance 2 % of the
  view depth, or a quarter of the effect's radius where that is less). What the history takes in is the mean of the 3 x 3 new terms on the texel's
  surface, and it is kept within their range, so occlusion that is gone does not linger. A texel without a
  history (a first frame, `View::cut`, a surface that has just come into view) keeps its own term; the noise
  counts the frames since the history began, so a frame that starts over is the same image whatever came before.
- **Blur and upsample** (`ss_gtao_blur_fs`, full resolution): the 4 x 4 term texels around the pixel (one period of
  the noise tile), each weighted by how well its depth continues the pixel's depth gradient (a reversed depth is
  linear over a plane on the screen; tolerance 2 % of the view depth), so other surfaces do not bleed in; all 16
  alike where the term is new, and over the first 8 frames of the history more and more as a tent 2 texels to
  either side (equal weights give 2 x 2 pixel steps on every gradient, which a term without noise shows); then
  `occlusionStrength`. The result goes into alpha of the mask the surfaces read for traced occlusion (sampler 6,
  `FrameUniforms::options.w` bit 2): with ray-traced sun shadows the traced mask, its rgb kept by the pipeline's
  write mask, else a mask of its own. Surfaces built on `Surface.hlsli` take it without changes.
- **Cost** on the M4 Pro at 1080p (offscreen, [Performance](performance.md#screen-space-ambient-occlusion)): native
  backend `gtao` 0.50 ms in the demo's shadows section (its own prepass 0.03 ms; 0.41 before the accumulation),
  0.22 ms in the ray tracing section, where it replaces the occlusion rays (0.17 before), 0.30 ms in the tunnel
  (0.25 before); SDL GPU's Metal driver, before the accumulation and not measured since: frame p50 1.33 to
  1.79 ms (shadows section) and 1.58 to 2.00 ms (ray tracing section).
- **Test** `renderer_screen_space_ambient_occlusion` (64 x 64, a box on the ground under ambient light only; SDL
  GPU's Metal driver, Vulkan through MoltenVK, the native backend): 0.940 of the light without it next to the box
  (the rays: 0.822), 1.000 on open ground and on the box's top; the fallback from `RayTraced` the same image and
  named in `fallbacks()`; on the native backend with traced sun shadows the shadow stays (0.965 of the frame
  without GTAO, open ground 1.000, next to the box 0.930) and no prepass of its own is drawn.
  `renderer_screen_space_occlusion_accumulates` (the same scene and backends): with a still camera frames 1 and 2
  differ by 0.352 levels on average, frames 17 and 18 by 0.039; after the camera moves 1 m sideways the ground is
  occluded next to the box (0.926; a first frame there 0.940) and not where the box was on the screen (1.000); a
  frame with `View::cut` is the image a new renderer's first frame gives.
- **Limits.** Only what is on the screen occludes: nothing behind the camera, off the screen or hidden behind a
  nearer surface, and a thin object seen edge on occludes as if it were thick behind. Half resolution and the
  8 x 8 pixel footprint soften the contact (0.940 against the rays' 0.822 in the test's small image). No bent
  normals, no occlusion of translucent surfaces. Without motion vectors the history follows the camera only: the
  occlusion around a moving object settles over the frames after it has passed (kept short by the range of the new terms; looked at
  in still captures of the Outpost game's walker and of a turning camera, not in motion on a screen). The first
  frames after a cut show one frame's noise, as before.

### Screen-space reflections

Since 2026-11-07 (0.10.0). `Reflections::ScreenSpace`, or `Reflections::RayTraced` with
`RenderSettings::screenSpaceFallbacks` (off by default; the same flag as GTAO's) where the rays are not available
(SDL GPU, the default off Apple platforms, and the native backend without `gpu::Caps::rayTracing`): reflections of
what the previous frame showed. They need a sampleable depth and `Rgba16Float` targets; else the sky's reflection,
with a line in `fallbacks()`. Where the device traces, `RayTraced` stays traced; `ScreenSpace` set by the game runs
SSR there too. `RenderStats::screenReflections` says whether it ran: not in a frame without a previous image (the
first one, after a cut or a resize, or after a frame without SSR), which keeps the sky's reflection.

- **G-buffer.** Where something is traced, the ray tracing prepass's depth and G-buffer; else a prepass of its own
  (depth with the G-buffer's normal, roughness, albedo and metallic: the opaque batches with the G-buffer pipelines,
  `surface_gbuffer_fs` where a surface has one; timed range `prepass`, its draws in `screenPrepassDraws`), shared
  with GTAO.
- **March** (`ss_reflect_fs` in `src/render/shaders/screenspace.hlsl`, timed range `ssr`): moved from Ashfall's
  `ssr_fs` (`shaders/scene.hlsl` at Ashfall `2d5db57`, the same author) and generalized. At half resolution (the
  top-left pixel of every 2 x 2 block), up to `reflectionRoughness`: one ray along a GGX visible-normal sample of
  the G-buffer's normal and roughness (as the traced reflections; Ashfall: the mirror direction), camera-relative,
  48 steps from 0.5 % of the view depth, each 1.1 times the last (about 4.8 view depths), stepped linearly in clip
  space. The hit is the first depth the ray passes behind by less than 3 % of that depth or two steps' depth, and
  above the tangent plane of the ray's origin (within a pixel of a grazing floor the ray seems behind the floor
  itself), refined by 5 bisections. Its confidence fades for rays toward the camera (what they would hit is not on
  the screen), hits on the back of a surface, near the screen's border, near the march's end and where the hit was
  outside the previous frame's image. Its color is the previous frame's HDR image (before TAA) at the hit's position
  in that frame (the previous view-projection, moved by the camera's movement), clipped at 64 as the traced
  reflections' radiance.
- **Resolve** (`ss_reflect_resolve_fs`, full resolution, `Rgba16Float`): the 4 x 4 term texels around the pixel,
  weighted by the depth gradient as GTAO's blur (tolerance 2 % of the view depth) and by a Gaussian of 0.8 + 6 x
  roughness pixels; the colors also by 1 / (1 + brightness) (Karis's average), so a single ray that finds a lamp does
  not stay a bright square. Since 2026-12-09 the brightest of the 16 rays counts as no brighter than the next one,
  and as that much less of a hit (a lone ray that found a lamp over rippled water was a dot that changed every
  frame), and a ray takes no hit inside a lamp that draws its own image
  ([Lamps' images](#lamps-images-in-smooth-surfaces)). Surfaces built on `Surface.hlsli` take rgb in place of the sky's reflection as the traced
  reflections (sampler 7, `FrameUniforms::options.w` bit 64 beside bit 8), weighted by its alpha, the confidence: the
  sky's reflection where the screen has nothing.
- **History.** After the HDR pass a copy of the image (timed range `ssr history`), kept with the camera-relative
  view-projection and the camera's position; dropped when SSR is off.
- **Cost** on the M4 Pro at 1080p (offscreen, [Performance](performance.md#screen-space-reflections)): native backend
  `ssr` 0.12 ms in the materials section, 0.18 ms in the shadows section (their own prepass 0.09 and 0.08 ms, the
  copy 0.08 to 0.18 ms), 0.09 ms in the ray tracing section in place of the traced reflections (0.51 ms), 0.70 ms in
  the tunnel in place of the traced ones (3.65 ms; its 1286 x 724 render size); SDL GPU's Metal driver frame average
  1.66 to 1.91 ms (materials), 1.34 to 1.65 ms (shadows) and 3.34 to 5.23 ms in the tunnel (the march about 1.2 ms at
  half of 1080p).
- **Test** `renderer_screen_space_reflections` (64 x 64, a mirror floor before an emissive box; SDL GPU's Metal
  driver, Vulkan through MoltenVK, the native backend): the first frame has no previous image and shows the sky's
  reflection (66 105 198), the second the box's red (247 9 14, the traced reflections' 247 7 14), the open floor
  still the sky; the fallback from `RayTraced` the same and named in `fallbacks()`; on the native backend with traced
  sun shadows SSR reads the traced prepass's G-buffer and draws no prepass of its own.
- **Limits.** Only what the previous frame showed is reflected: nothing behind the camera, off the screen or
  hidden, so a mirror the camera looks straight at shows the sky, and an object moving fast is reflected a frame
  late. One ray per 2 x 2 pixels and a spatial resolve only: rough surfaces near bright lights keep a fine grain (the
  tunnel's lower walls in captures on both backends, finer under TAA than under MetalFX's temporal upscaling). Surfaces are taken to be 3 % of their depth thick, so a thin
  object can be hit through. Translucent surfaces keep the sky's reflection. Cost grows with the render size: about
  2 ms on the M4 Pro at 1080p in the tunnel on SDL GPU.

### Denoising

The traced signals (the sun's visibility and the occlusion, the local light shadows, the reflections, the indirect
light) are noisy at one or two rays per pixel. `RenderSettings::rayDenoiser`:

- `Temporal` (the default; needs the motion vectors, else `Spatial`): per signal a history at the render size,
  reprojected with the motion vectors and dropped where the previous depth disagrees by more than 5 %, clamped to the
  mean plus or minus 1.25 to 2.5 standard deviations of the new 3 x 3 neighbourhood, blended with a history length
  of up to 16 frames (shadows and occlusion), 24 (reflections, shorter on smooth surfaces) or 32 (indirect light), then
  two a-trous passes (steps 1 and 2) weighted by the surface's plane (`TemporalFilter.cpp`, `raydenoise.hlsl`;
  after SVGF, Schied et al. 2017, without its variance estimate). Anti-lag: where the neighbourhood's mean is further
  from the history than its noise explains, the history is cut short, so a moved shadow is there in the next frame
  even where it is a few pixels thin and the clamp alone lets the old value through. A camera cut drops the history.
- A history is good for what moves with the camera too (since 2026-12-22): the motion vectors say where a pixel was,
  not how far away, so the previous depth may agree either with the point standing still or with one that keeps its
  distance to the camera (`rtPreviousUv` in `RayCommon.hlsli`). Until then only the first counted. From a seat inside
  a moving boat or car nothing ever had a history: the traced shadows, reflections and the probes' light of the
  whole cabin were one frame's noise, and flickered.
- The per-pixel indirect light (since 2026-11-07) also keeps each pixel's standard deviation over its history (an
  exponentially weighted variance with the history's weights, `rt_temporal_deviation_fs`) and clamps and cuts with
  no less than it, and takes a third a-trous pass (step 4). At one ray per pixel the 9 new samples around a pixel
  often agree by chance (all of them see the sky, or none does: a floor under a roof, the ground under a fence), and
  their spread alone collapsed then: the clamp and the anti-lag pulled the history to their mean, so the light never
  settled (grain all the time, also in a still scene) and its mean came out darker. The sun's shadow and the occlusion
  keep the filter as it was: a shadow edge that moves with the sun widens a pixel's deviation too, and the floor let
  it trail more (measured in the demo; [Performance](performance.md#the-denoiser-in-a-still-scene)).
- The reflections and the local lights' soft shadows keep that deviation too (since 2026-12-24): they have one ray per
  pixel as well, and rough walls and the lamps' penumbras flickered for the same reason. A reflection's history and
  filter radius follow the roughness up to 0.5 (`rtMirrorWeight`). Until then they followed its share of
  `reflectionRoughness`, so a higher cutoff made every surface noisier. Numbers:
  [Performance](performance.md#reflections-and-lamp-shadows-in-a-still-scene).
- `Spatial`: the stage 9 blurs for the sun and the occlusion (3 x 3 and 5 x 5, depth-aware) and the a-trous passes
  alone for the rest; TAA's history then averages the frames.
- `Upscaling::TemporalDenoised` (below) skips both: MetalFX denoises the raw signals.

Test `renderer_temporal_ray_denoiser` (one ray against eight): temporal mean 0.02 (0.00 % of the pixels over 16),
spatial 0.50 (1.17 %); frame to frame 0.01 against 0.27. `renderer_ray_tracing_refit_and_compaction`: a moved
shadow about 7 pixels across reads 57 in the first frame after the move (settled 30, lit 579; 399 before the
anti-lag). `renderer_indirect_light_settles` (native backend): a floor under a black roof, lit only by the sky past
its edges, reads 0.1752 with the temporal denoiser after 64 frames and changes 0.3 % from frame to frame; the spatial
filter's mean over 64 frames is 0.1778. With the indirect light's filter as it was before 2026-11-07: 0.0244
against 0.0987, 9.8 % from frame to frame. `renderer_rough_reflections_settle` and `renderer_lamp_shadows_settle`
(native backend) check the same for a rough floor that mirrors a small bright panel and for a penumbra: 0.1305 and
0.0934 with 1.8 and 1.6 % from frame to frame, the spatial filter's means 0.1258 and 0.0885. Before 2026-12-24: 0.0804
and 0.0760 with 100.9 and 11.8 %.

### Path tracer

`RenderSettings::pathTracer` (native Metal backend; else the real-time frame) replaces the HDR pass. It has two uses:

- **A mean**, to compare the real-time effects with. Every frame adds one path per pixel through another point of the pixels
  to a running mean (`Rgba32Float`) until `pathSamples` (1024). A change of the camera, the environment, the lights, an
  instance's transform, a skinned pose or a material, or of `pathBounces` (4) starts it again. So does time on a scene with
  water: stop the clock for a still. A camera that creeps by less than a millimetre counts as standing.
- **A live frame**, with `Upscaling::TemporalDenoised` (`ActiveEffects::pathLive`): one path per pixel and frame, finished by
  MetalFX's denoising upscaler from the first surface's depth, motion, normal, roughness and albedo. Set `renderScale` to 0.5
  for speed. Rain, snow and particles are drawn over it.

The live frame uses the resolved wave slope close to the camera. It gradually restores the spread of
unresolved slopes as the sampled footprint covers 10 to 40 cm along the water. At grazing angles one
pixel can span several metres. Live limits the length of that footprint for the wave textures, steers
the reflected ray with the longer waves and narrows its angular spread near the horizon. This
one-sample approximation preserves a low shoreline in motion. It only applies to the camera's
reflection on open water. The still reference samples the full distribution. The denoiser gets the water body's colour,
the Fresnel reflectance and part of the reflected object's colour where the reflection is narrow.
Through a translucent surface the guides follow the opaque background or the water, independently of
which paths passed through the surface. Against the sky the nearest pane supplies finite depth.

At each hit: the emissive light, the sun (a random point of its disc, with a shadow ray), one local light chosen at random
(with a shadow ray), then the next direction from the standard surface's BRDF (GGX visible normals or a cosine lobe by the
Fresnel weight) or from the clear coat over it, Russian roulette after the second bounce; translucent surfaces are crossed
with the probability of their transparency. Fog and haze lie between two places over the water. A path's brightness has a
bound that rises with the samples, against sparks. No game passes run before `PostHdr`; bloom and tone mapping follow. For
the mean MetalFX's temporal scalers have nothing to resolve: they become the spatial one below render scale 1, or bilinear.

The first surface comes from the depth prepass: its textures at full size, what a vertex shader moved, and what no ray meets
(`InstanceDesc::rayTraced = false`, woods of pictures for one). Later hits know nothing of those: such a wood is missing in
the sea's mirror image. They read the hit textures of 256 x 256. Hits on custom surfaces use the material's values, or their
own function where they have ray hits (also for the first surface, unless there is a `gbufferShader`). The mean does not track arbitrary vertex motion outside the ray scene.

Nonmetallic cutouts with backlighting and `QUENCH_SURFACE_TRACED_SUN` pass the share of the sun and sky
visible through the crown to the path tracer. The prepass encodes the sun filter's luminance in the
metallic channel and the sky visibility in the normal length. The first hit uses them for direct
sunlight and indirect light respectively. The ordinary frame retains the standard G-buffer encoding.

With an RGBA16F frame, alpha-blended `onSurface` marks with `rayTraced = false` and zero softness
can project a distant tree's shadow. Both path modes draw them against the opaque depth and combine
them with the first visible opaque surface. A wave or a closer opaque object hides the mark. The
layer reuses the sun mask in HDR format. Its transforms and material values enter the mean's state.

The scene's water: a path from the eye follows both what the surface mirrors and what lies in it, later ones choose by the
Fresnel reflectance. The surface has the slopes of the waves and of the short ripples, those narrower than the ray as spread.
Light falls off in the water, the scattered light comes from the formula of the raster water with a shadow ray from a random
place on the way, and the bed has caustics. A cosine-weighted ray tests how much sky reaches the
water under nearby cover. Its reach is 8 m and the test fades out from 60 to 80 m from the camera.
Missing: whitecaps and storm foam, the slopes of a wake (its foam is there), lamps
that shine into the water, `MaterialDesc::waterLight`, the high clouds of the visible sky.

Tests on native Metal: `renderer_path_tracer_furnace`, a white sphere under a uniform sky of radiance 1, reads 0.976 in the
middle, 0.984 half way out and 0.846 at the silhouette pixel (sky 0.999): the BRDF's Fresnel and single-scattering GGX lose
a few percent toward grazing views, as in the raster path. `renderer_path_tracer_water` compares the colour of shallow and
deep water with the raster frame, the live frame with the mean, and looks for a surface that no ray meets.

### Texture filter

The game chooses how the materials' textures are filtered, usually in its graphics menu. The settings may change every frame:

- `RenderSettings::textureFilter`: `Bilinear`, `Trilinear` or `Anisotropic` (the default).
- `textureAnisotropy`: 1 to 16 taps along a pixel's footprint, 4 by default. On a floor seen from `h` metres up the footprint
  is longer than `n` times its width from about `n * h` metres away, and beyond that the texture blurs. From the eyes of someone
  standing, 4 reaches 7 m and 16 reaches 27 m.
- `textureUpscaleBias`: with `Upscaling::Temporal` or `TemporalDenoised` below scale 1, read the levels for the target's size
  (`log2(renderScale)`, -0.74 at 0.6). Off by default. Without it the upscaler gets textures already blurred for the smaller
  frame. It has no effect with bilinear and spatial upscaling, which would only show more shimmer.
- `textureMipBias`: a bias of the game's own on top.

The biases need `gpu::Caps::samplerLodBias` (Vulkan and Direct3D 12 off Apple platforms, native Metal from macOS 26 and iOS 26), elsewhere they are
ignored. `RenderStats::textureAnisotropy` and `textureMipBias` say what the frame used. Shadow maps and rays keep the engine's
filter. A game that uses `SceneAssets::fitTextures()` with the bias passes the target's height, not the smaller frame's, or the
sharper level may not be loaded. The sea's waves follow the anisotropy above 8 and both biases, also on devices without
`samplerLodBias`. A surface shader that fades fine detail by the pixel's size should measure the footprint's
short side: by the long one the detail goes at a shallow angle whatever the filter does.

### Flicker filter

`RenderSettings::flickerFilter` (0 to 1, off by default) calms slats, gratings, railings and stairs whose spacing nears a rendered
pixel. There the sub-pixel jitter meets the lit sides everywhere in one frame and the gaps everywhere in the next. TAA and
the temporal upscalers clip their history to what is around the pixel now, so the whole patch flashes. With slats 15 cm apart,
a field of view of 50 degrees and 648 rendered rows this happens around 100 m away, at 1080 rows around 170 m.

The pass runs on the image before TAA or the temporal upscaler. It follows the mean colour of 5 x 5 pixels over some 8 frames, the
length of the jitter's cycle, along the motion vectors. Where that mean goes to and fro, the pixel gets the difference back, never more
than it is off its own mean. It leaves alone what changes one way (shadows, waves, new surfaces) and edges, where the
neighbourhood differs more in itself than from frame to frame. The first frames of a grating that comes into view may still flash. It needs TAA or
`Upscaling::Temporal` and does not run with the path tracer or `TemporalDenoised`. Timed range `flicker filter`.
It cannot bring back a grating that is finer than a pixel: that is one even tone.

When a foreground object passes over a more distant surface, the background can briefly
inherit the colour of the object. The filter keeps the last reversed depth and motion with
the trend. If either frame has more than 0.05 pixel of motion on either axis and the depths
differ by more than 5 % of the larger value, it starts again with the current colour.
At similar depths it also starts again when the speeds differ by more than half a pixel
per frame plus 10 % of the larger speed. Speed is the larger absolute component in
rendered pixels per frame. A pixel can carry the motion of water or glass in front of
a moving object. To limit trails in that case, the weight of the current frame grows
from 1/8 to 1 as the faster motion crosses more of the five-pixel neighbourhood in
one frame. Projection jitter alone leaves the history of stationary slats intact. Both trend textures
use `Rgba16Float`, together 16 bytes per rendered pixel while the filter is active.

### Upscaling

`RenderSettings::upscaling`, with `renderScale` (the native Metal backend has MetalFX: `gpu::Caps::spatialUpscaling`,
`temporalUpscaling`; `gpu::CommandBuffer::upscale`, timed range `upscale`):

- `Bilinear` (the default): tone mapping scales the smaller image up, as before.
- `Spatial`: below scale 1, MetalFX's spatial scaler takes the anti-aliased HDR image (TAA or none) to the target size
  before bloom and tone mapping.
- `Temporal`: MetalFX's temporal scaler takes the jittered HDR image, the depth and the motion vectors in place of
  TAA's resolve, also at scale 1 (anti-aliasing only). The jitter goes in as the image's shift in input pixels,
  `(-jx, +jy)` of the projection's offset, and the motion scale as `(-width, -height)`; of the four sign choices this
  one came out closest to the native frame in the test.
- `TemporalDenoised` (stage 11, `gpu::Caps::denoisedUpscaling`: MetalFX's temporal denoised scaler, from macOS 26
  and iOS 26 on GPUs that support it; the M4 Pro and the A20 Pro do): the HDR image with the traced signals
  unfiltered, its depth and motion, and the G-buffer turned into diffuse albedo (albedo times one minus metallic),
  specular albedo (the split-sum reflectance of the roughness and the view angle), the normal and the roughness
  (`rt_denoise_inputs_fs`), denoised and scaled up in one pass in place of TAA and the engine's denoiser; the
  exposure goes in as `UpscaleDesc::exposure`. It needs something traced and TAA's inputs; otherwise it falls back
  to `Temporal` with the engine's denoiser, or to bilinear. With the path tracer it finishes
  the live frame ([Path tracer](#path-tracer)). A frame without its inputs is scaled by a blit and the scaler's history reset.
- Without the capability: bilinear, with the anti-aliasing the settings ask for. After MetalFX the game's `PostHdr`
  passes get the target-size image and no depth (`PassContext::depth` is empty). The scene's depth in its own, smaller
  size is in `PassContext::renderDepth`: read it by uv.
- Test (`render_metal_native.renderer_upscaling`, against native TAA at full size): spatial from 0.5 mean 1.63 (2.03 % of the
  pixels over 16), temporal mean 1.15 (3.81 %). `renderer_denoised_upscaling` (soft shadows and occlusion at one
  ray and half size against eight rays at full size): the denoising scaler mean 1.08 (1.27 % over 16), frame to
  frame 0.11; the temporal scaler with the engine's temporal denoiser 1.45 (1.81 %), 0.01.

### Fallbacks

`Renderer::effects()` is what runs after the device check; `RenderSettings` is what the game asked for. The choice is
made from what the device supports (`gpu::Device` format queries and `gpu::Caps`), never from the platform, and a
change is logged once. `Renderer::fallbacks()` keeps those lines for the current settings, one per effect that
fell back, with its reason ("ray-traced shadows: the device has no ray tracing (gpu::Caps::rayTracing); shadow
maps"), so a game can show them (the demo's "Frame and fallbacks" panel); it is empty when every effect runs as set:

| Effect | Needs | Fallback |
|---|---|---|
| Shadow cascades | a sampleable depth texture array | no shadows (`shadowCascades = 0`) |
| Casters in front of a cascade | `gpu::Caps::depthClamp` | without it they are clipped (pancaking off) |
| Translucent shadows (transmittance) | a renderable, sampleable `Rgba16Float` array | dithered into the depth |
| TAA | a sampleable scene depth and an `Rg16Float` target | FXAA |
| HDR target | `Rgba16Float` | `Rg11b10Ufloat` |
| Ray-traced sun shadows | `gpu::Caps::rayTracing`, the ray query shaders, a sampleable depth | shadow cascades |
| Ray-traced ambient occlusion | the same | GTAO with `screenSpaceFallbacks`, else none |
| Screen-space ambient occlusion (GTAO) | a sampleable depth, `Rg16Float` targets | none |
| Ray-traced local light shadows (also area lights) | the same | shadow maps if `localShadowMapSize` is set and a depth array is sampleable (area lights' soft, read in a screen-space pass); else unshadowed |
| Ray-traced reflections | the same and the hit shaders | SSR with `screenSpaceFallbacks`, else the sky's reflection |
| Screen-space reflections (SSR) | a sampleable depth, `Rgba16Float` targets | the sky's reflection |
| Probe grid, per-pixel indirect light | the same and the hit shaders | `skyAmbient` and `groundAmbient` |
| Screen probes (`Gather`) | the same, a sampleable depth and an `Rg16Float` target (the motion vectors) | the screen-space gather, else `skyAmbient` and `groundAmbient` |
| Mirror rays of panes | ray-traced reflections | the sky cube in the panes |
| [Soft edges](#soft-edges) | a sampleable depth and an `R32Float` target; not in the path tracer's frame | hard edges |
| Solid leaves for the rays of diffuse light | `gpu::Caps::computeShaders` | the leaves' textures, at more cost |
| Path tracer | the same and the hit shaders | the real-time frame |
| Temporal ray denoiser | a sampleable depth and an `Rg16Float` target (the motion vectors) | spatial |
| Spatial upscaling (MetalFX) | `gpu::Caps::spatialUpscaling`, render scale below 1 | bilinear in tone mapping |
| Temporal upscaling (MetalFX) | `gpu::Caps::temporalUpscaling` and TAA's inputs | bilinear, with TAA or FXAA |
| Denoising upscaling (MetalFX) | `gpu::Caps::denoisedUpscaling`, a traced effect, TAA's inputs | temporal upscaling with the engine's denoiser, then bilinear |
| Volumetric clouds | sampled `Rgb10a2Unorm` and `R16Float` 3D textures, a renderable `Rgb10a2Unorm` 2D array and a renderable `R16Float` 2D texture (copied into them), `Rgba16Float` targets | the 2D cloud layer |
| Sky cube | a renderable, sampleable `Rgba16Float` cube | the sky's reflection without clouds |
| Rain | renderable, sampleable `Rgba16Float` 2D textures and a sampleable depth format (the cascades'); not in the path tracer's mean | no rain |
| Snow | the same as the rain | no snow |
| Rain shafts | the rain or the snow, and clouds (they read the clouds' weather map) | none |
| Water | a sampleable depth format, renderable and sampleable `Rgba16Float` and `Rg16Float` 2D arrays and an `R32Float` target | no water |
| The water's waves on the GPU | `gpu::Caps::computeShaders` and their compute pipelines | on the CPU, 64 modes per side at most |
| The water's shores (the bed map) | a renderable and sampleable `R16Float` 2D array and a sampleable depth format; instances marked as the bed | the sea as deep everywhere: the waves whole to the waterline, no surf |
| [Ray-traced water reflections](water.md#ray-traced-reflections-on-nearby-water) | `waterRayReflections`, `waterReflections`, Medium or High water and ray lighting | screen space and the sky |
| The scene's reflection in the water, caustics | `Water::Medium` or `High` (`waterReflections`, `waterCaustics`) | the sky's reflection only; no caustics |
| Wakes | the pipelines of the wake map and the trail map (`waterWakes`, a wake body in reach) | none |
| The view from under the water, a water with an end | their pipelines | the surface from above only; a bounded water is not drawn |

Shadow lookups use `Gather` on the depth texture and compare in the shader (1, 4 or 12 Poisson taps, each a bilinear
2 x 2 comparison) instead of a comparison sampler: MoltenVK reports no `mutableComparisonSamplers`, and SDL GPU's
comparison sampler then fails Vulkan validation (`VUID-VkDescriptorImageInfo-mutableComparisonSamplers-04450`). The
result is the same filtering on Metal and Vulkan.

### Game passes

`addPass(stage, name, fn)` adds a callback that runs every frame until `removePass`, in the order added within a
stage. It gets a `PassContext`: the command buffer, the open render pass (none in `PostHdr`), the frame uniforms
(already pushed to uniform slot 0 of both stages; read them through `quench/Frame.hlsli`), the color and depth
textures with their formats and sizes, and the cascade index in `Shadow`. Pipelines of a pass must use
`PassContext::colorFormat` and `depthFormat`; the demo's light discs cache one pipeline per format pair.

## Surface shaders

A game's material shading is a surface function in HLSL, lit by the engine:

```hlsl
#include "quench/Surface.hlsli"

#if defined(QUENCH_STAGE_FRAGMENT) // materials, textures and lighting exist in the fragment stage only
QuenchSurface checker(QuenchSurfaceInput i) {
    QuenchSurface s = quenchStandardSurface(i); // base color, textures, roughness, metallic, emissive
    s.albedo *= fmod(floor(i.world.x) + floor(i.world.z), 2.0) == 0.0 ? 1.0 : 0.5;
    return s;
}
#endif

#define QUENCH_SURFACE checker
#include "quench/SurfaceEntries.hlsli"
```

```cmake
quench_add_shaders(my_game NAME my_surface SOURCE shaders/checker.hlsl
    ENTRIES surface_vs:vertex surface_fs:fragment surface_basic_fs:fragment surface_local_shadows_fs:fragment)
```

```cpp
const render::SurfaceId checker = *renderer.addSurface({
    .vertexShader = quench::shaders::my_surface.find("surface_vs"),
    .fragmentShader = quench::shaders::my_surface.find("surface_fs"),
    .basicFragmentShader = quench::shaders::my_surface.find("surface_basic_fs"),
    .localShadowFragmentShader = quench::shaders::my_surface.find("surface_local_shadows_fs"), .name = "checker"});
scene.addMaterial({.surface = checker, .params = {...}});
```

- `QuenchSurfaceInput`: world position, normal (flipped on back faces), view direction, uv, color, the instance's
  `custom` vector, pixel position, front face, tangent (world space; w the bitangent sign, turned around by a
  mirroring transform). `quenchNormalFromMap(i, texel)` turns a normal map texel into a world normal. `QuenchSurface`:
  albedo, opacity, roughness, metallic, shading normal, emissive, occlusion, anisotropy and its direction (stage 12;
  a surface that fills `QuenchSurface` itself instead of starting from `quenchStandardSurface` sets `anisotropy` to
  0), the clear layer (`coat`, `coatRoughness`, `coatReflectance`, ["Clear coat"](#clear-coat)) and `backlightTint`.
  Start from `(QuenchSurface)0` or `quenchStandardSurface` and members added later do no harm.
- `surface_gbuffer_fs:fragment`, passed as `SurfaceDesc::gbufferShader`, writes the surface's own normal, roughness
  and albedo into the prepass of the traced effects, cut out as the surface cuts itself. Build it for every opaque
  surface. Without it these effects see the material's values, leaves without their holes, and the main pass cannot
  start from the prepass's depth ("Reducing raster work", also for `QUENCH_SURFACE_CUT`, which a function that
  discards by itself needs).
- The material is `quenchMaterial` (`MaterialUniforms`: base color, emissive, roughness, metallic, cutoff, the texture
  mask, `params[4]`); its textures are `quenchTexture0..3` with `quenchSampler0..3`; `quenchHasTexture(n)` tells
  which are set (unset ones sample white).
- With rain (since 2026-11-07, [Rain](#rain)) the entries `surface_fs`, `surface_basic_fs`,
  `surface_local_shadows_fs` and `surface_gbuffer_fs` call `quenchApplyRain(s, i)` after the surface function: the
  material's `weather` (`MaterialDesc::wetness`, `puddles`, `water`) makes the surface wet where the rain reaches it.
  A file that defines `QUENCH_SURFACE_NO_RAIN` before including `SurfaceEntries.hlsli` keeps its surface dry (a
  surface under glass, a screen, an effect); one that wants other rules calls `quenchApplyRain` itself in its
  function and defines it. With snow (since 2026-11-08, [Snow](#snow)) they then call `quenchApplySnow(s, i)`: the
  material's snow (`MaterialDesc::snow`) lays the weather's snow cover on faces looking up where the snow reaches;
  `QUENCH_SURFACE_NO_SNOW` keeps it bare the same way.
- Define `QUENCH_SURFACE_BACKLIGHT` before including `quench/Surface.hlsli` to let a thin surface
  transmit some of the direct light incident on its back. It is a scalar expression clamped to 0..1.
  `QuenchSurface::backlightTint` multiplies the albedo of the transmitted light.
  `quenchStandardSurface` sets the multiplier to white. Set it explicitly if building the surface
  from scratch. The resulting transmission is clamped per channel to 0..1. It peaks looking into
  the light and takes the same shadowed irradiance as the front. For the sun the cascade lookup
  offsets the receiver towards the lit face, tapering to zero at grazing incidence. This keeps
  a thin sheet from blocking its own backlight. The direct term applies to the sun, point and
  spot lights in `quenchDirectLight`. With ambient lighting, downward-facing sheets also transmit
  a share of the skylight from above, scaled by occlusion. The screen's probes bring the light that falls on the
  back from everywhere. Ray hits (also the path tracer's) let the sun through as well. The probe grid alone, the
  per-pixel indirect light and area lights keep their usual shading.
- `quenchBakedShade(share, world)` turns a baked share of the surroundings' light (a leaf deep in a crown, the
  ground under it) into the surface's `occlusion`: the share itself where nothing else knows what stands around,
  little of it where the screen's probes or a ray's hit see that themselves.
- Define `QUENCH_SURFACE_ENVIRONMENT` before that include to name a function
  `float4 f(QuenchSurfaceInput i, QuenchSurface s, float3 R, float roughness, float3 sunlight, inout float3 ambient)`.
  In a forward pass it receives the reflection direction and perceptual roughness of the specular lobe, the
  sun colour under the clouds, and the diffuse light from the sky or probes before material occlusion.
  Adjust that light for local visibility or a precomputed transfer field. Return linear specular radiance
  in RGB and how much of the sky reflection to replace in alpha. The engine still applies the material BRDF
  and ambient occlusion, and gives priority to traced diffuse light and high-confidence reflection hits.
  Direct lights and emissive radiance are independent. Guard the function with
  `#if defined(QUENCH_STAGE_FRAGMENT) && !QUENCH_SURFACE_HIT`. See `tests/render/shaders/custom.hlsl`.
- Define `QUENCH_SURFACE_SUN_FILTER` before that include to name a function
  `float f(QuenchSurfaceInput i, float visibility)`. It receives the cascaded map's sun visibility
  and returns a replacement clamped to 0..1, before the translucent shadow tint. It runs only in the
  forward shadow-map path. The Water section uses it on submerged sand. Guard the function with
  `#if defined(QUENCH_STAGE_FRAGMENT) && !QUENCH_SURFACE_HIT` if it reads the shadow map.
- Define `QUENCH_SURFACE_TRACED_SUN` before that include to name a function
  `float3 f(QuenchSurfaceInput i, float3 visibility)`, the same for ray-traced sun shadows. The rays start at the
  depth of the image, along its slope, and what faces away from the sun there gets none of its light. A picture of a
  tree that turns to the camera faces away from the sun in every view against the light, whatever its leaves do:
  such a surface returns its own shade instead.
- `QUENCH_SURFACE_VERTEX` names `void f(inout QuenchVertexIn v, InstanceData instance)`, run before the transform
  (wind, procedural motion). Build `surface_shadow_vs:vertex` too and pass it as `SurfaceDesc::shadowVertexShader`, so
  the shadows move with it. The ray tracing structures hold the mesh as it is, not as the function draws it, and the
  rays of ambient occlusion, shadows and reflections start from where it is drawn: on one side of a closed mesh that
  is inside the mesh the rays meet, and every such ray would end on the inside of its far wall (a swaying trunk had a
  black band down its lee side under ray-traced occlusion). So a surface with a shadow vertex shader is taken as one
  that moves, and the rays pass the back of its single-sided opaque and cut-out instances, as the rasterizer culls
  it; their front still ends a ray where the mesh stands unmoved, and double-sided and translucent ones are as
  before. Such an instance's hits are candidates the shaders decide (`RayInstanceData::maps.w`), which costs more
  than an opaque instance's. Test `renderer_rays_pass_the_back_of_a_moved_surface`. The demo's checker ground (`examples/demo/shaders/checker.hlsl`) and the test shader
  `tests/render/shaders/custom.hlsl` are examples; the demo's plants (`examples/demo/shaders/plants.hlsl`) sway in
  the weather's wind with `quenchWindSway` from `quench/Wind.hlsli` ([Wind and lightning](#wind-and-lightning)).
- Define `QUENCH_SURFACE_LOCAL` before including `quench/Surface.hlsli` to get the pixel's place in the mesh's own frame:
  `QuenchSurfaceInput::local` (the vertex as drawn, before the transform), `localNormal` (unit, turned toward the
  viewer) and `axes` (`mul(d, i.axes)` turns a direction of that frame into the world, `mul(i.axes, d)` back). Use it for
  what sticks to a moving object: drops, dirt, wear. A pattern on the world position would slide over the object, and
  two kilometres from the origin it is no finer than 0.25 mm. It costs four more varyings, in this surface only. Ray
  hits do not have the fields: keep their use out with `#if !QUENCH_SURFACE_HIT`. See `tests/render/shaders/local.hlsl`.
- A surface used by cut-out or translucent materials also builds `surface_shadow_fs:fragment` and
  `surface_transmittance_fs:fragment` and passes them as `SurfaceDesc::shadowFragmentShader` and
  `transmittanceShader`, so its shadows have its own holes and opacity. Without them those shadows use the standard
  surface's opacity (base color alpha, texture 0 alpha, vertex alpha). In these entries `QuenchSurfaceInput::view`
  points toward the sun and `pixel` is the shadow map texel; `surface_vs` projects with the cascade there
  (`DrawUniforms::info.z`).
- `surface_basic_fs:fragment`, passed as `SurfaceDesc::basicFragmentShader` (since 2026-11-06, after stage 12), is
  `surface_fs` compiled without the area lights, the anisotropic lobe and the area light shapes (`QUENCH_SURFACE_FULL`
  is 0 in it). The renderer draws with it in frames without area lights, for materials without anisotropy that are
  not an area light's shape; elsewhere with `surface_fs`. The standard surface and the demo's checker have it.
  Without it a surface draws everything with `surface_fs` and pays for those paths in every pixel (5 to 8% of the M4
  Pro's unpaced frame rate at 1080p in the demo's sections; with it within 0.6% of before stage 12;
  [Performance](performance.md#the-tunnel)).
- `surface_local_shadows_fs:fragment`, passed as `SurfaceDesc::localShadowFragmentShader` (since 2026-11-07, after
  0.9.0), is `surface_fs` with the local lights' shadow maps (`QUENCH_SURFACE_LOCAL_SHADOWS` is 1 in it; "Local light
  shadow maps" above). The renderer draws every material of the surface with it in frames with such maps (where an
  area light has maps, its transparent materials only: the opaque ones read the screen pass), so `surface_fs` and
  `surface_basic_fs` carry no code for them. Without it the surface's local lights stay unshadowed
  in those frames (but for its opaque materials in frames with the screen pass).
- `addSurface` creates the opaque pipeline at once (and the basic one), so a shader that does not fit the interface
  fails there with an error, not at the first draw.

### Ray hits of surfaces

Since 2026-11-07 (0.11.0) a surface's function can also shade its ray hits: the traced reflections, the indirect
light, the probe grid's rays and the path tracer, where the hits otherwise take the standard surface from the
material's values ("Ray-traced lighting" above). The game lists its surface files in one set; the engine's tracing
entries are compiled again with them at build time, and the hit calls the function of the instance's surface through
a switch over the list:

```cmake
quench_add_ray_hits(my_game NAME my_hits SURFACES shaders/checker.hlsl shaders/foliage.hlsl)
```

```cpp
const render::SurfaceId checker = *renderer.addSurface({
    .vertexShader = quench::shaders::my_surface.find("surface_vs"),
    .fragmentShader = quench::shaders::my_surface.find("surface_fs"),
    .rayHitShaders = &quench::shaders::my_hits, .rayHit = 1, // its number in SURFACES, from 1
    .name = "checker"});
```

- `quench_add_ray_hits()` (`cmake/QuenchShaders.cmake`) writes a source that includes `src/render/shaders/raylight.hlsl`
  with `QUENCH_RT_SURFACES` 1 and a generated `QuenchRaySurfaces.hlsli` with every listed file in a namespace of its
  own and `quenchRaySurface(n, input, through)` (`through`: the light a surface with `QUENCH_SURFACE_BACKLIGHT`
  lets to its other side), and compiles the 12 tracing entries (with and without normal maps) through
  `quench_add_shaders()` as ray query entries (DXC; no entries without it, then the hits take the standard surface).
  Every listed file is compiled into the same source: functions and globals may share names across files, macros may
  not (each file's `QUENCH_SURFACE` and `QUENCH_SURFACE_VERTEX` are undefined after it).
- In the hits `QUENCH_SURFACE_HIT` is 1 (0 elsewhere). `Surface.hlsli` then declares no resources and no lighting
  (`quenchShade`, `quenchDirectLight`, `quenchAmbient`), `SurfaceEntries.hlsli` no entries, and the trace shader
  provides `quenchMaterial` (the material's base color, emissive, roughness, metallic, cutoff, texture mask, params
  and anisotropy, filled per hit) and `quenchTexture0..3` with `quenchSampler0..3`: the textures' 256 x 256 copies in
  the hit arrays, every `Sample`, `SampleLevel`, `SampleBias` and `SampleGrad` reading the level the engine chose:
  the one of the ray's footprint in mirrors and in a pool's floor, level 0 for the spread rays of diffuse light
  (white where a texture is not in the arrays; `quenchHasTexture` is false then). `ddx`, `ddy` and `fwidth` are 0 (a hit has no
  pixel footprint: the checker's filter becomes the plain checker). `QuenchSurfaceInput` is built as the raster
  builds it: the hit's position, the interpolated normal of the side the ray hit, the tangent, `view` toward the ray's
  origin, uv, the vertex color times the instance's color, the instance's `custom` vector, `pixel` 0 and `front`. A
  surface that declares resources of its own keeps them out with `#if !QUENCH_SURFACE_HIT`.
- The function's albedo, opacity, roughness, metallic, normal (dropped when it faces away from the ray's origin),
  emissive and anisotropy replace the standard surface's; `occlusion` is not used. Shadow and occlusion rays still
  read the standard surface's opacity (cut-out and translucent casters), and `QUENCH_SURFACE_VERTEX` deformations are
  not in the acceleration structures.
- A renderer takes one set (`addSurface` refuses a second one and a `rayHit` without `rayHitShaders`). The set's
  pipelines (for the tracing passes, two more for the path tracer) are made in the first frame that traces an instance of
  such a surface; where they fail (logged once) the engine's are used. The other frames use the engine's own
  pipelines; `RenderStats::rayHitSurfaces` counts the instances whose hits run their function.
- The demo's checker grounds have their hits (`examples/demo/CMakeLists.txt`, `demo_hits`): the ray tracing
  section's mirror and gold spheres show the ground's cells instead of its mean color (`demo_raytracing_mirror_native`,
  [Demo](demo.md#checks)). Test
  `renderer_ray_hits_run_surface_functions`: the test surface `flat` (no lighting, its emissive from `params[0]`,
  green; the material's base color red) on two boxes over a mirror, the left one with its hits in the set: the
  raster shows both green (15 243 15), the mirror the left one green (16 243 16) and the right one red from the
  material's values (200 20 20), the path tracer the same (15 243 15 and 208 17 17), on the native Metal backend.

### Shader library and shared uniforms

`shaders/quench/` is included by engine and game shaders: `Common.hlsli` (constants, hashes, noise), `Brdf.hlsli`,
`Shadows.hlsli`, `Sky.hlsli`, `Fog.hlsli`, `Tonemap.hlsli`, `Fullscreen.hlsli`, `Frame.hlsli` (the frame uniforms),
`Clouds.hlsli` (the cloud shadow, the cloudy sky and the sky cube's reflection), `Rain.hlsli` (where the rain
reaches, the wetness grid, the puddles' relief and the rain's rings), `Cube.hlsli` (a cube face's texel
directions), `WeatherField.h` (the weather field, also compiled as C++ by `quench_weather`),
`WaterLight.hlsli` (the light the waves throw at what stands over them), `Gather.hlsli` (what a pixel takes from the
screen's probes),
`Bindings.hlsli` (the `QUENCH_UNIFORM` / `QUENCH_TEXTURE` / `QUENCH_SAMPLER` / `QUENCH_STORAGE` register macros for
SDL GPU's spaces), `Surface.hlsli` and `SurfaceEntries.hlsli`. `SceneUniforms.h` defines the uniform structs once for
C++ (`quench::shader::FrameUniforms`, ...) and HLSL through `Shared.h`: only 16-byte members (`vec4`, `mat4`), so
the C++, HLSL, std140 and MSL layouts agree (`pushUniforms` checks at compile time that a block is a multiple of 16
bytes).

## Settings

`RenderSettings`: render scale (0.25..1) and upscaling (bilinear, MetalFX spatial, temporal or temporal denoised),
sun shadows (shadow maps or ray traced), cascades (0..4), shadow map size, shadow distance, shadow filter (1, 4 or
12 taps), translucent shadows (transmittance map or dithered), shadow rays and softness, ambient occlusion (none, ray
traced or screen space) with its rays, radius and strength, the screen-space fallbacks of the traced effects
(`screenSpaceFallbacks`), local light shadows (0..4) and the size of their shadow maps where
they are not traced (`localShadowMapSize`, 0: none), reflections (sky, ray traced or screen space) with
their roughness limit and range, indirect light (sky, probe grid, ray traced, screen space, hybrid or the screen's probes) and
its range, the probe spacing, the probe updates (every probe per frame, 1/2, 1/4 or 1/8), the probe cascades (1..4), probe relocation and classification, the ray
denoiser
(spatial or temporal), the path tracer with its bounces and samples, anti-aliasing (none, FXAA, TAA) and sharpening,
bloom (strength, threshold), the sun's glare and its ghosts, the eye's adaptation to the dark, sky on or off and the
clear color, the clouds (off, 2D layer, volumetric) with their resolution, accumulation, steps, shadows and how far
the exposure follows them, and the sky cube's size and faces per frame, the rain (off, low, medium,
high) with its shafts and rainbow, the snow (off, low, medium, high), the lightning (off, on), the particles (off, GPU,
CPU) and their density, the water (off, low, medium, high) and its waves on the GPU or the CPU, tone curve (ACES,
AgX), vignette, dither.
`setSettings` can be called every frame; the targets are recreated only when a size, the shadow map size or the set
of active effects changes.

## Statistics

`Renderer::stats()`: instances and draws in the HDR pass, culled instances, instances and draws in the shadow
cascades and in their transmittance maps, moved instances (motion vectors), local lights used, the 3D resolution,
pipelines created, and (stage 8) skinned instances and vertices posed this frame and the skinning pass's GPU time
(`skinningGpuMs`, -1 where `Caps::gpuTiming` is false or before the first measurement), and (stage 9) the top
level's instances and the bottom levels built and refitted this frame (`rayInstances`, `rayBuilds`, `rayRefits`),
and (stage 11) the bottom levels compacted this frame (`rayCompactions`), whether the top level was refitted
(`rayTopRefit`), the GPU memory of the acceleration structures, tables, hit texture arrays and probe atlases
(`rayMemoryBytes`), the material textures in the hit arrays (`hitTextures`) and what the hits wanted of each array
(`hitColorTexturesWanted`, `hitDataTexturesWanted`), the probes traced (`probes`) and the
path tracer's samples (`pathSamples`), and (stage 12) the area lights among the frame's lights (`areaLights`) and
the lights that took another light's shadow channel (`localShadowChanges`), and (2026-11-07, 0.10.0) the
lights with shadow maps, their maps, the instances and draws in them (`localShadowLights`, `localShadowMaps`,
`localShadowInstances`, `localShadowDraws`), whether GTAO ran and the draws of its prepass (`screenOcclusion`,
`screenPrepassDraws`), whether SSR ran (`screenReflections`), and (stage 13) the clouds drawn, the march's size, how
overcast it is around the camera and the sky cube's faces drawn (`clouds`, `cloudWidth`, `cloudHeight`,
`cloudCover`, `skyCubeFaces`), and the rain drawn, the precipitation at the camera, the streaks, splashes and
objects in the rain map, whether the shafts and the rainbow were drawn and the cover over the camera (`rain`,
`rainAtCamera`, `rainStreaks`, `rainSplashes`, `rainOccluders`, `rainShafts`, `rainbow`, `rainCover`), and the
snow drawn, the snowfall and the snow's share of the precipitation at the camera and the flakes (`snow`,
`snowAtCamera`, `snowShareAtCamera`, `snowFlakes`), and the lightning's light at the camera and the flashes lit
(`lightning`, `lightningFlashes`), and (stage 14) the particle systems drawn, their live particles, their slots and
this frame's spawns, the trails drawn and their strips' vertices (`particleSystems`, `particles`, `particleSlots`,
`particleSpawns`, `trails`, `trailVertices`), and (stage 16) the water drawn, whether its waves came from the GPU,
their modes per side, the surface's rings and triangles, the significant wave height and the point and spot lights
that light it (`water`, `waterCompute`, `waterModes`, `waterRings`, `waterTriangles`, `waterHeight`,
`waterLights`), its bed map, the steps of the scene's reflection, caustics, the wake map and the view from under it
(`waterBedInstances`, `waterBedLayers`, `waterBedDraws`, `waterWash`, `waterReflectionSteps`, `waterCaustics`,
`waterWakes`, `waterWakeSteps`, `waterWakeMap`, `waterUnder`), and the rays of the screen's probes at most, whether
the main pass started from the prepass's depth, whether traced light was asked for with nothing in its range, whether
plants had a pass of their own and whether the sun's glare was drawn (`gatherRays`, `depthReused`, `raysIdle`,
`plantPass`, `sunGlare`).
The demo shows them and its scenarios check them (`draws`, `shadow_draws`, `transmittance_draws`, `lights`,
`area_lights`, `local_shadow_changes`, `local_map_lights`, `local_maps`, `local_map_draws`, `moved`,
`render_w`, `skinned_instances`, `skinned_vertices`, `ray_instances`, `ray_builds`, `ray_refits`,
`ray_compactions`, `ray_top_refit`, `ray_memory_mb`, `hit_textures`, `probes`, `path_samples`, `screen_occlusion`,
`screen_prepass_draws`, `screen_reflections`).

GPU time per pass (stage 9, where `gpu::Caps::gpuPassTiming`: the native Metal backend): `Renderer::render` wraps its
passes in timed ranges of the command buffer it records into, `upload` (the instance and light buffers), `accel`
(with `blas`, the bottom levels' builds, refits and compactions, and `tlas`, the top level, inside it),
`prepass` (with the G-buffer, the motion vectors for the temporal denoiser as `motion` inside it, and the denoising
upscaler's inputs) and
`raytrace` (ray tracing; `rays`, `denoise`, `probes` with `probe_rays`, `reflections` with `mirror_rays`, and
`indirect` inside it), `path` (the path tracer), inside `raytrace` also `gather` (the screen's probes, with `gather_rays` and `gather_resolve`) and `panes`
(the panes' targets and their mirror rays), `gtao` (screen-space ambient occlusion, after its own `prepass` where
nothing is traced), `ssr` (screen-space reflections: the march and the resolve), `cloud_noise` (once), `weather`, `clouds` and `sky_cube` (the clouds),
`rain_map` (the rain occlusion map and the weather maps' rain regions), `rain_shafts` (after `hdr`), `rain` (the
streaks and splashes, after `taa` or `upscale`) and `snow` (the flakes, after `rain`), `particles_sim` (the
particles' compute step) and `particles` (the particles', the trails' and the heads' draws, after `snow`),
`water_waves` (the water's waves: the spectrum, the transform and the cascades' textures), `water_bed` (the bed
map, in the frames in which it moves), `water_wakes` (the steps of the wake map and the trail map) and `water` (the copies of the image and
the depth, the view from under the water and the surface's draw, inside `hdr`),
`shadows` (the
cascades and their
transmittance maps), `local_shadows` (the local lights' shadow maps), `local_filter` (their screen pass where an area
light has maps, after its own `prepass`), `hdr` (opaque, sky, transparent and the game's passes in them), `taa` (motion vectors and the
resolve), `upscale` (MetalFX), `bloom`, `glare` (the sun's) and `tonemap` (with FXAA and the overlay passes), `ssr history` (after
`hdr`). A range whose effect is off
records nothing; the game's `PostHdr` passes are in no range of the renderer. The app reads them per frame
(`app::FrameStats::gpuPasses`, inside its `game` range); the skinning pass has its own command buffer and stays in
`skinningGpuMs`. [Performance](performance.md#gpu-time-per-pass) has the numbers.

## Skinned meshes

Stage 8 ([Animation](animation.md#gpu-skinning)). A mesh with `MeshDesc::skin` (one `SkinVertex` per vertex: four
joint indices into the mesh's joints and 16-bit weights) and `jointCount` is skinned; its vertices are in the bind
pose. `Scene::setJointPalette(instance, palette, teleport)` gives an instance one matrix per joint (joint model
matrix times inverse bind matrix, as `animation::AnimationSystem::skinPalette` computes; `SceneAssets` does the same
for cooked models). Before the first palette an instance shows the bind pose.

Every frame the renderer runs one compute pass (`skin_cs` in `src/render/shaders/skin.hlsl`, `skin_morph_cs` for
blend shapes, 64 vertices per group,
linear blend or dual quaternion skinning of positions, normals and tangents) over the skinned instances that are drawn in view or in a shadow
cascade, into each instance's range of a shared vertex buffer; the shadow, main and velocity passes then draw those
vertices like a rigid mesh, with the surface shaders unchanged (also the cut-out and translucent shadow casters,
which draw them with their surface's `surface_vs`). Two output buffers alternate, so the velocity pass
(`velocity_skin_vs`) has last frame's skinned positions and TAA gets motion vectors of the deformation; a palette
set with `teleport` has none. Culling uses bounds from the palette: per joint the sphere around the bind-pose
vertices it moves, transformed by the joint's matrix. The skinning runs in its own command buffer, so its fence gives
`skinningGpuMs` where the backend measures GPU time (Metal). A mesh with a bad skin (a joint index out of range, no
joints, a skin entry count other than the vertex count) is refused with an error by `Scene::addMesh`. The compute
pass needs `quench::gpu`'s compute support, which every SDL GPU backend has; there is no CPU skinning fallback.

An unchanged pose is not skinned again (since 2026-11-07): `setJointPalette` with the matrices the instance already
has is ignored (no motion either), and an instance whose palette did not change and that was skinned in the frame
before gets its vertices by a copy from the frame before's buffer, in a copy pass after the compute pass
(`RenderStats::skinnedReused`). Animation LOD's held poses are such palettes
([Animation](animation.md#animation-lod)); with a crowd of 260 held at every 4th frame the skinning pass took 0.46
instead of 1.75 ms on the M4 Pro. `render.renderer_reuses_unchanged_skins` checks that the image from copied
vertices is the one from skinned vertices, also when an instance's range in the buffer moves.

Dual quaternion skinning (since 2026-11-07) is chosen per instance: `InstanceDesc::skinning` (`Skinning::Linear`,
the default, or `Skinning::DualQuaternion`) or `Scene::setSkinning(instance, skinning)`; `SceneAssets::setSkinning`
sets it per skin of a cooked model. The renderer writes such an instance's palette as dual quaternions (three float4
per joint: the rotation, the dual part and the uniform scale, converted on the CPU), and `SkinUniforms::counts.w` is
1 for them. A twisted or bent limb keeps its volume (no "candy wrapper"); a joint's non-uniform scale or shear is
lost. Its culling bounds grow by the largest joint sphere, since a vertex can move out of the joints' hull on an arc
([Animation](animation.md#gpu-skinning)).

### Blend shapes

Blend shapes (morph targets, since 2026-11-07) are a mesh's: `MeshDesc::morphs` (`MorphVertex`: position, normal
and tangent offsets, one per vertex and target, the first target's first) and `morphTargetCount` (at most 256),
checked by `Scene::addMesh`. An instance's weights come from `Scene::setMorphWeights(instance, weights)` (one per
target, fewer: the rest 0; all 0 until set); `SceneAssets::setMorphWeights` sets a cooked model's by its target
names ([Assets](assets.md#quench_cook)). They are applied in the skinning pass, before the joints: a vertex moves by
the sum of the weighted position offsets, its normal is the normalized sum of its normal and the weighted normal
offsets, and its tangent the sum of its tangent and the weighted tangent offsets, made perpendicular to the new
normal and normalized (w kept); then the vertex is skinned, or written as it is for a mesh without joints, which
goes through the same pass. Any weight is allowed (negative, above 1). Only the targets whose weight is not 0 are
read: they are listed per instance as (target, weight) rows in front of its palette rows
(`SkinUniforms::morph`: their count, the first row, 1 when the mesh has joints), so with every weight 0 the
vertices are the mesh's own, bit for bit. The blend shapes have an entry of their own, `skin_morph_cs`, for
instances with weights and meshes without joints; skinned instances without weights keep `skin_cs`, which with
the blend shapes inside it was 10% slower for them ([Performance](performance.md#blend-shapes)). The culling bounds grow by the sum of each weight's magnitude times its
target's largest position offset (times the largest joint scale for skinned meshes). A change of weights moves the
instance like a changed palette (TAA motion vectors), unchanged weights are copied from the frame before, and ray
tracing builds and refits the instance's bottom level from the deformed vertices.

Checked by `render.renderer_blend_shapes` (a rigid box through a normal map: no weights and weights back at 0
bit for bit the image of the mesh without blend shapes; three sets of weights, also negative and above 1, the image
of the mesh morphed on the CPU by the formula above: 0 pixels more than 2 levels apart, while 892 to 1138 of the
4096 pixels differ from the unmorphed box; a shape that moves the box into view counts for culling),
`renderer_blend_shapes_before_skinning` (linear and dual quaternion: 0 pixels apart from the mesh morphed on the
CPU and then skinned, 169 differ from the unmorphed bars), `renderer_blend_shape_motion_vectors` and
`renderer_ray_traced_blend_shape_shadows` (the shadow follows the weight; native Metal backend), on Metal, Vulkan
through MoltenVK and the native Metal backend, and `scene_assets_blend_shapes`.

## Limitations

- Ray tracing: the shadow and occlusion rays start from a normal made from the depth, not the shading normal, offset
  by 0.2 % of the view distance. Rays read the standard surface's opacity (base color, texture 0 and vertex alpha)
  and hits the standard surface's shading from the material's values and textures (256 x 256 copies, at most
  `rayHitTextures`; normal maps without a strength, as in the raster), or a surface's own function where its hits are in
  a `quench_add_ray_hits()` set (no derivatives), never `surface_shadow_fs`; `QUENCH_SURFACE_VERTEX`
  deformations are not in the acceleration structures. Skinned casters further than `shadowDistance` are not in
  them. Hits are lit by local lights without shadow rays. Reflections are one bounce (a mirror in a mirror shows the
  second one lit, not reflecting); rough surfaces above `reflectionRoughness` keep the sky's reflection (SSR has the same cut-off). The probe grid's cascades are around one point (the finest one does not follow
  what is near the camera when `View::probeCenter` is elsewhere), each of the same counts; it is a few frames
  behind changes of light (n times more with `probeUpdatePeriod` n: halfway in about 18 n frames, within 10 % in
  about 70 n). Without `probeRelocation` its probes stay in walls (a probe inside a wall is dark and its
  neighbours' visibility hides it); relocation is a heuristic from 64 rays a frame (a thin wall between rays can be
  missed, and the offset moves a little from frame to frame as the rays turn), and a probe that cannot get out
  within 0.45 spacings stays. Classification leaves out a probe after 8 updates without a surface near it, so a
  surface that appears in open air gets the grid's light only after the left-out probes' quarter of rays find it.
  Turns are a fixed round-robin, not chosen by priority (a probe near the camera or in changing
  light is not traced sooner), and the hysteresis does not shorten with n. The temporal denoiser has no variance
  guidance in its blur and no disocclusion boost: newly visible areas are noisy for a few frames. The per-pixel
  indirect light's deviation floor makes it follow a sudden change of light (the sun jumping by 60 degrees) a little
  more slowly in the first 8 frames than before (its 99th percentile error 12 levels at frame 8 against 9; about
  equal at 16 frames, lower from 32 on), and a light change smaller than one ray's noise is followed over the
  history's 32 frames; its third a-trous pass blurs the indirect light over about 15 pixels on one plane. Without ray tracing local lights are unshadowed unless
  `localShadowMapSize` is set; the point and spot lights' shadow maps are hard (a 4 x 4 filter, not softened by
  `sourceRadius`), the area lights' soft by an estimate (one mean blocker depth per pixel) and missing on transparent
  surfaces, and all of them dither translucent casters. The path tracer refracts in the scene's
  water only, and its translucency is a coin flip.
- Area lights: a tube's LTC has no end caps (-4.7 % against the integral for a 1.2 m tube of 5 cm); the traced
  shadow is the light's mean visibility, not weighted over the shape; anisotropic surfaces take the LTC with a bent
  normal and the mean roughness; rays do not see the shapes' emission in the real-time frame; at most 8 area lights
  per frame. The path tracer's light samples use the Karis G term and its BRDF samples the exact Smith G1 (-2.4 %
  on the disk test).
- Clear coat: ray hits outside the path tracer do not know it (a lacquered hull in a mirror is its paint), and an area
  light has no highlight of its own in it. Only the nearest pane of a pixel has a traced mirror image. The panes
  behind it take the sky cube.
- Mirror images in lacquer are traced for half of the blocks of a frame. Where the history is lost (a cut, the edge
  of something moving) a block has its neighbours' image for a frame.
- Screen probes: 9 rays a tile are few, and the picture lives off the averages over 32 and 12 frames. After a cut or
  behind a moving edge the light is soft for some frames, and a small change of the light takes about half a second
  to come through at 60 frames per second. What is much thinner than 8 pixels borrows the light of the surfaces
  around it. The transparent surfaces keep the probe grid's light.
- MetalFX's denoising scaler was measured and compared with references in tests and in demo captures on the Mac;
  in motion it has not been looked at by a person yet.
- MetalFX's temporal scaler cost about 2.1 ms of GPU time at a 1080p output in the demo (vsync, GPU clocks not
  fixed), so a half-size frame with it was not much cheaper than a native one with TAA
  ([Performance](performance.md#measurements)).

- Translucent shadows: a caster is one layer (its faces toward the sun; double-sided materials both), with no
  thickness, absorption along the path, refraction or caustics. A receiver between two translucent casters that share
  a map texel takes both tints; within 4 map texels behind a caster it takes only part of the tint (none within 2).
  The map has half the shadow map's resolution, so these shadows are softer than solid ones.
- Cut-out and translucent casters run their surface function in the cascades' passes (cost per shadow texel); a
  custom surface without `surface_shadow_fs` / `surface_transmittance_fs` is cut by the standard opacity instead of
  its own.
- The motion vectors use the instance transforms and skinning only: a `QUENCH_SURFACE_VERTEX` deformation does not
  reach TAA (moving vertices smear a little under TAA). A moving cut-out object writes its motion only where the
  frame's depth is its own (within 0.1% of the distance), so its holes keep the motion of what is behind them; a
  surface less than 0.1% of the distance behind a hole takes the object's motion. A moving alpha-blended object's
  motion covers what is seen through it.
- Skinning: four joints per vertex, linear blend or dual quaternions (without non-uniform scale or shear); blend
  shapes with dense offsets (every target read in full for every vertex, no sparse or compressed targets, no
  per-target bounds); every drawn skinned
  instance whose palette changed is skinned every frame (an unchanged one is copied from the frame before; no
  skinning LOD); the output buffers grow with the skinned vertices drawn (two copies).
- Clouds ([Weather](weather.md#limitations)): the traced effects see an overcast amount, not single clouds; the
  cloud shadow map covers 24 km on the plane y = 0; looked at in motion by the user in the demo on the Mac and the
  iPhone 17 (2026-11-08: fine), their cost on a phone not measured.
- No MSAA, no image-based lighting from a cubemap (the sky model is the environment; with clouds the sky cube is the
  sky reflection's, not the ambient light's), shadows of local and area
  lights only by rays or shadow maps (at most 4), at most 64 local lights per frame (8 of them area lights), shaded by
  screen tiles without depth slices ([Many lights](#many-lights)); ray hits use the nearest 16.
- One render per scene and frame (several views of one scene need a scene per view).
- Still on the roadmap: Ashfall's sun shafts, terrain, projected decals
  (flat ones are there since 2026-11-14, [Decals](#decals)), quality
  presets (particles are there since 2026-11-08, [Particles](particles.md#limitations)). GPU timing per pass exists only on the
  native Metal backend (SDL GPU has no timestamps inside a command buffer).
