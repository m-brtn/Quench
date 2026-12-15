# Windows PC test for Quench and Cruiser

Start here on the Windows PC. This is the real hardware check in Quench's
`docs/roadmap.md`, stage 15 part 1. Compare SDL GPU on Direct3D 12 and Vulkan
with identical settings. Native Vulkan ray queries and DXR are later work.
Use the player's existing checkouts and GPU. No cloud setup, remote access,
driver changes or machine setup scripts. In particular, skip
`tools/windows/setup_machine.ps1` and `check.ps1` on this PC. They assume a
disposable machine and can change system settings or replace a checkout.

## Before building

Read local AGENTS.md and the quench-game skill where present. Check both
working trees and preserve local edits and builds in progress. Reuse an
existing compatible build directory if available. Record both HEADs,
local changes, OS, adapter and driver version. The baseline is Quench
v0.24.14 (d635333) and Cruiser 6efd6b5. Later documentation commits are fine.
Use an x64 Visual Studio developer PowerShell with MSVC, Windows SDK,
CMake 3.28+, Ninja, Python 3, Git and Git LFS. Use short paths. Dependencies
including DXC download on the first configure. Keep LF line endings.
Cruiser requires authorized access to its private repository. If unavailable,
continue with Quench and report which checks remain.

## Build

Adjust the two paths to the actual checkouts. Quench may be named engine.
Check each external command's exit code. Stop that build at the first failure
and preserve the first compiler or shader error. Do not silently disable
warnings, tests or graphics effects.

```powershell
$engine = 'C:\src\Quench'
$game = 'C:\src\cruiser'
Get-CimInstance Win32_VideoController | Select-Object Name, DriverVersion
Set-Location $engine
git status --short --branch
git rev-parse HEAD
cmake --preset windows-release
cmake --build --preset windows-release --target quench_demo --parallel 6
$demo = "$engine\build\windows-release\examples\demo\quench-demo.exe"

Set-Location $game
git status --short --branch
git rev-parse HEAD
git lfs pull
cmake --preset release -B build/win-pc -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded "-DFETCHCONTENT_SOURCE_DIR_QUENCH=$engine"
cmake --build build/win-pc --target cruiser --parallel 6
$cruiser = "$game\build\win-pc\cruiser.exe"
```

The override makes both binaries use the same local Quench. Keep it in the
local build cache. Leave the game's published GIT_TAG intact.

## Compare both drivers

Run offscreen first. Use separate output folders. Skip only unavailable
targets. Check each log for the actual adapter, selected driver and failed
checks. A Microsoft Basic Render Driver or WARP run is a software result.
Report a failed driver separately and continue with the other one.

```powershell
$out = Join-Path $engine ("build\windows-report-" + (Get-Date -Format yyyyMMdd-HHmmss))
foreach ($driver in 'direct3d12','vulkan') {
    $dir = Join-Path $out $driver
    New-Item -ItemType Directory -Force -Path "$dir\sky","$dir\house","$dir\bench" | Out-Null
    $opts = @('--gpu-driver',$driver,'--offscreen','--no-settings','--audio-device','null')
    if ($demo -and (Test-Path $demo)) {
        & $demo @opts --frame-size 1280x720 --script "$engine\examples\demo\scenarios\water_skies.txt" --user-dir "$dir\sky" 1> "$dir\sky.log" 2> "$dir\sky.stderr"
        "sky $LASTEXITCODE" | Set-Content "$dir\status.txt"
        & $demo @opts --frame-size 1920x1080 --benchmark-all 5 --user-dir "$dir\bench" 1> "$dir\bench.log" 2> "$dir\bench.stderr"
        "benchmark $LASTEXITCODE" | Add-Content "$dir\status.txt"
    }
    if ($cruiser -and (Test-Path $cruiser)) {
        & $cruiser @opts --frame-size 960x540 --script "$game\scenarios\water_house_lod.txt" --user-dir "$dir\house" 1> "$dir\house.log" 2> "$dir\house.stderr"
        "house $LASTEXITCODE" | Add-Content "$dir\status.txt"
    }
}
```

Confirm 36 sky checks and 19 house checks per driver. Inspect the captures.
Compare Water in both `bench/benchmark.json` files. Report the measured frame
times, resolution, settings and FPS if available. These timings describe the
demo. Keep game measurements separate. If the user requests a live run, try
one window at a time with the same camera, scale and quality on each driver.

```powershell
& $demo --section water --gpu-driver direct3d12 --no-settings
& $demo --section water --gpu-driver vulkan --no-settings
& $cruiser --saltmarsh --gpu-driver direct3d12 --no-settings
& $cruiser --saltmarsh --gpu-driver vulkan --no-settings
```

Check water, stars, storm clouds, vegetation, shadows and house detail.
Return a short table for both drivers and paths to the logs, captures and
reports. Keep results local and omit personal identifiers. Do not mark the
real hardware task complete until the user has reviewed both live views.
