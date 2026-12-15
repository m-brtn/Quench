# Test the locally built Windows binaries without changing either checkout or installing tools.
param(
    [string]$Game = (Join-Path $PSScriptRoot '../../../cruiser'),
    [string]$Output,
    [switch]$Show
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/../..").Path
if (!$Output) { $Output = "$root/build/rays-$(Get-Date -Format yyyyMMdd-HHmmss)" }
$demo = "$root/build/windows-release/examples/demo/quench-demo.exe"
$tests = "$root/build/windows-release/tests/quench_gpu_device_tests.exe"
$gameExe = "$Game/build/win-pc/cruiser.exe"
Add-Type -AssemblyName System.Drawing

function Test-RayFrame([string]$File) {
    $bmp = [Drawing.Bitmap]::new($File)
    try {
        # The white-frame regression leaves only sky at the top. Sample the lower two thirds.
        $mid = 0
        $total = 0
        for ($y = [int]($bmp.Height / 3); $y -lt $bmp.Height; $y += 4) {
            for ($x = 0; $x -lt $bmp.Width; $x += 4) {
                $c = $bmp.GetPixel($x, $y)
                if ($c.G -gt 12 -and $c.G -lt 244) { $mid++ }
                $total++
            }
        }
        if ($mid -lt 0.1 * $total) { throw "Too few midtones in $File ($mid of $total)" }
        "Frame $([IO.Path]::GetFileName($File)) $mid/$total midtones" | Add-Content "$dir/status.txt"
    } finally { $bmp.Dispose() }
}

function Invoke-RayCheck([string]$Name, [string]$Exe, [string[]]$Options) {
    $arguments = @{}
    if ($Options.Count) { $arguments.ArgumentList = $Options }
    $p = Start-Process -FilePath $Exe @arguments -PassThru -Wait -NoNewWindow `
        -RedirectStandardOutput "$dir/$Name.log" -RedirectStandardError "$dir/$Name.stderr"
    "$Name $($p.ExitCode)" | Add-Content "$dir/status.txt"
    "$driver $Name $($p.ExitCode)"
    if ($p.ExitCode -ne 0) { throw "$Name failed. See $dir" }
}

$names = 'QUENCH_DXR','QUENCH_VKRT','SDL_GPU_DRIVER','QUENCH_TEST_GPU_DRIVER'
$old = @{}
foreach ($name in $names) { $old[$name] = [Environment]::GetEnvironmentVariable($name) }
$failures = 0
try {
    foreach ($driver in 'direct3d12','vulkan') {
        $env:SDL_GPU_DRIVER = $env:QUENCH_TEST_GPU_DRIVER = $driver
        $env:QUENCH_DXR = $env:QUENCH_VKRT = '1'
        $dir = "$Output/$driver"
        New-Item -ItemType Directory -Path $dir | Out-Null
        $opts = @('--gpu-driver',$driver,'--no-settings','--audio-device','null','--user-dir',"`"$dir`"")
        try {
            Invoke-RayCheck device $tests @()
            if (!(Select-String -Quiet -Path "$dir/device.log" -Pattern 'rayTracing 1,')) { throw "No ray queries on $driver" }
            $off = $opts + @('--offscreen','--frame-size','640x360','--script')
            foreach ($case in 'raytracing_desktop','raytracing_mirror','tunnel_path') {
                Invoke-RayCheck $case $demo ($off + "`"$root/examples/demo/scenarios/$case.txt`"")
            }
            foreach ($file in 'traced','path','demo_raytracing_mirror_native','demo_tunnel_path_native') {
                Test-RayFrame "$dir/$file.png"
            }
            if (Test-Path $gameExe) {
                Invoke-RayCheck cruiser $gameExe ($off + "`"$Game/scenarios/water_ray_queries.txt`"")
                Test-RayFrame "$dir/house_rt.png"
                Test-RayFrame "$dir/house_path.png"
            }
            if ($Show) {
                $live = $opts + @('--onscreen','--window','1280x720','--frame-size','1280x720','--microphone','fake')
                foreach ($app in 'demo','game') {
                    if ($app -eq 'game' -and !(Test-Path $gameExe)) { continue }
                    $script = "$dir/$app.txt"
                    @('wait 0.5','perf_begin live','wait 10','perf_end',"capture $app.png",'quit') |
                        Set-Content -Encoding ASCII $script
                    $view = $live + @('--script',"`"$script`"")
                    if ($app -eq 'demo') { Invoke-RayCheck $app $demo ($view + @('--section','raytracing')) }
                    else { Invoke-RayCheck $app $gameExe ($view + @('--saltmarsh','--ray-shadows')) }
                    Test-RayFrame "$dir/$app.png"
                }
            }
        } catch { Write-Warning $_; $failures++ }
    }
} finally {
    foreach ($name in $names) { [Environment]::SetEnvironmentVariable($name, $old[$name]) }
}
if ($failures) { throw "$failures driver runs failed. See $Output" }
