# Windows ray queries

The MSVC build extends the pinned SDL 3.4.18 drivers in the build tree. These paths use SDL for presentation,
pipelines, resource tracking and command submission. They are separate from the proposed standalone backends in
roadmap stage 15. No SDK installation or global environment change is required on a configured build machine.

Both are on by default on a discrete graphics card that has what they need, since 2026-12-24. An environment variable
decides otherwise: `0` turns the extension off, `1` asks for it on an integrated GPU too.

| SDL GPU driver | Process environment | Device requirement |
| --- | --- | --- |
| direct3d12 | `QUENCH_DXR` | DXR tier 1.1 and shader model 6.5 |
| vulkan | `QUENCH_VKRT` | Vulkan 1.2, buffer device address, KHR acceleration structures, deferred host operations and ray queries |

The extension only makes ray tracing available (`gpu::Caps::rayTracing`): a game still chooses its traced effects in
`RenderSettings`. The launch log should identify the hardware adapter and say `ray tracing yes`. A successful shader
build alone says nothing about device support.

From the Quench root, after building the demo and the sibling game as in WINDOWS_TEST.md, in a developer PowerShell:

```powershell
cmake --build --preset windows-release --target quench_gpu_device_tests --parallel 6
if ($LASTEXITCODE -eq 0) { .\tools\windows\ray_queries.ps1 -Show }
```

The script restores the environment after it runs. It writes logs, status and PNGs to a fresh build/rays-* folder.
Omit `-Show` for offscreen checks only. The optional live runs compare the Ray tracing section and Cruiser at
Saltmarsh with `--ray-shadows`. The latter changes only the sun shadows. Water still uses its real-time renderer.
The reference path tracer excludes water and particles. Hold a view still to let samples accumulate after asset
streaming. The script checks the lower part of the captures for the washed-out or black frame regression. This is
a smoke check, not an image similarity test.

The supported Windows shader layout is one scene after the read-only storage buffers in the fragment stage.
DXR also implements compute bindings. Both paths use the existing temporal filters and bilinear scaling.
Direct3D 12 reports GPU time per frame and per pass (`docs/performance.md`), Vulkan does not: compare the two by frame
times, keeping window and offscreen runs separate.
The SDL ray tables have a per-buffer limit just below 1 GiB. If the scene exceeds it, the renderer logs the size
and skips the ray build. Retest the driver integration whenever upgrading SDL, including resource lifetimes,
mirrored instances, refits and compacted geometry.
