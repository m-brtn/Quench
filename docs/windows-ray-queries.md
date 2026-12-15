# Windows ray queries

The MSVC build extends the pinned SDL 3.4.18 drivers in the build tree. These experimental paths use SDL for
presentation, pipelines, resource tracking and command submission. They are separate from the proposed standalone
backends in roadmap stage 15. Run the baseline in [WINDOWS_TEST.md](../WINDOWS_TEST.md) before enabling either
extension. No SDK installation or global environment change is required on a configured build machine.

| SDL GPU driver | Process environment | Device requirement |
| --- | --- | --- |
| direct3d12 | `QUENCH_DXR=1` | DXR tier 1.1 and shader model 6.5 |
| vulkan | `QUENCH_VKRT=1` | Vulkan 1.2, buffer device address, KHR acceleration structures, deferred host operations and ray queries |

Leave the variables unset for the standard SDL paths. The launch log should identify the hardware adapter and say
`ray tracing yes`. A successful shader build alone says nothing about device support.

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
There are no GPU timestamp measurements on these drivers. Use frame times, keeping window and offscreen runs separate.
The SDL ray tables have a per-buffer limit just below 1 GiB. If the scene exceeds it, the renderer logs the size
and skips the ray build. Retest the driver integration whenever upgrading SDL, including resource lifetimes,
mirrored instances, refits and compacted geometry.
