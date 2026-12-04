# Builds Quench on a Windows machine that tools/windows/setup_machine.ps1 has set up and runs its checks on the
# machine's GPU: the windows-release preset (MSVC, Ninja), the headless tests, the GPU, app and demo tests, the
# demo's smoke run with a capture and, on request, the demo's benchmark of every section. The steps follow
# .github/workflows/windows.yml, which runs them on a software adapter.
#
#   powershell -ExecutionPolicy Bypass -File C:\quench\check.ps1 -Ref main -BenchmarkSeconds 5
#
# Everything is offscreen and without sound. Each step's output goes to files in C:\quench\out\<time>\ (<step>.log
# and, for what it wrote to stderr, <step>.log.stderr: the engine's log is there), with a summary.txt; the folder is
# zipped beside itself at the end. The exit code is the number of steps that failed.
#
# Steps, costs and what has not been tried: docs/platforms.md, "A rented Windows machine with a GPU".
param(
    # A branch, a tag or a full commit hash of the repository.
    [string]$Ref = 'main',
    [string]$Repository = 'https://github.com/m-brtn/Quench.git',
    # SDL GPU's driver for the demo's runs: direct3d12 or vulkan. The tests use the default one, Direct3D 12.
    [string]$Driver = 'direct3d12',
    # Seconds a section in the demo's benchmark; 0: no benchmark.
    [int]$BenchmarkSeconds = 0,
    # Warnings do not stop the build (a compiler newer than the one the engine was built with last).
    [switch]$NoWerror,
    [switch]$SkipTests
)

# Not 'Stop': Windows PowerShell 5.1 turns a program's stderr lines into errors when its own output is redirected,
# as over SSH. Every program runs through Invoke-Step, which reads its exit code.
$ErrorActionPreference = 'Continue'

$root = 'C:\quench'
$source = Join-Path $root 'src'
$out = Join-Path $root ('out\{0}' -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force -Path $out | Out-Null
$summary = Join-Path $out 'summary.txt'
$script:failures = 0

function Note([string]$text) {
    Write-Host $text
    Add-Content -Path $summary -Value $text
}

# The files a step wrote: <name> (its standard output) and <name>.stderr (the engine's log goes there), those that
# exist.
function Get-StepLogs([string]$logName) {
    $file = Join-Path $out $logName
    return @(@($file, ('{0}.stderr' -f $file)) | Where-Object { Test-Path $_ })
}

# The lines of a step's files that match a pattern.
function Select-StepLines([string]$logName, [string]$pattern) {
    foreach ($file in (Get-StepLogs $logName)) { Select-String -Path $file -Pattern $pattern }
}

# Runs a program with its output in files of the results folder; true when it exited with 0. Start-Process joins
# the arguments with spaces and quotes none of them: an argument with a space in it brings its own quotes. The wait
# is for the program itself, not for what it leaves running (the compiler's helpers stay for minutes), and with
# -TimeoutSeconds it ends there: the program and what it started are stopped, and the step has failed.
function Invoke-Step([string]$name, [string]$exe, [string[]]$arguments, [string]$logName, [string]$directory = $root,
                     [int]$TimeoutSeconds = 0, [switch]$Quiet) {
    $logFile = Join-Path $out $logName
    $errors = '{0}.stderr' -f $logFile
    $start = Get-Date
    $code = -1
    $ending = ''
    $process = Start-Process -FilePath $exe -ArgumentList $arguments -WorkingDirectory $directory -NoNewWindow `
        -PassThru -RedirectStandardOutput $logFile -RedirectStandardError $errors
    if ($process) {
        try {
            $null = $process.Handle # held from here on: the exit code can be read after the program has ended
            if ($TimeoutSeconds -le 0) {
                $process.WaitForExit()
            } elseif (-not $process.WaitForExit($TimeoutSeconds * 1000)) {
                & taskkill.exe /PID $process.Id /T /F | Out-Null
                $process.WaitForExit(10000) | Out-Null
                $ending = ', stopped after {0} s' -f $TimeoutSeconds
            }
            if (-not $ending) { $code = $process.ExitCode }
        } catch {
            $ending = ', {0}' -f $_.Exception.Message
        }
    } else {
        $ending = ', not started'
    }
    if ((Test-Path $errors) -and (Get-Item $errors).Length -eq 0) {
        Remove-Item -Path $errors -ErrorAction SilentlyContinue
    }
    $seconds = [int]((Get-Date) - $start).TotalSeconds
    if ($code -eq 0) {
        if (-not $Quiet) { Note ('ok      {0} ({1} s)' -f $name, $seconds) }
        return $true
    }
    $script:failures += 1
    Note ('FAILED  {0}: exit code {1} after {2} s{3}, {4}' -f $name, $code, $seconds, $ending, $logName)
    foreach ($file in (Get-StepLogs $logName)) {
        Get-Content -Path $file -Tail 25 -ErrorAction SilentlyContinue | ForEach-Object { Write-Host ('    {0}' -f $_) }
    }
    return $false
}

function Finish {
    Note ('{0} step(s) failed' -f $script:failures)
    $zip = '{0}.zip' -f $out
    Compress-Archive -Path $out -DestinationPath $zip -Force
    Write-Host ('results: {0}' -f $zip)
    exit $script:failures
}

# The Visual Studio developer environment (x64), as in the workflow: cl, cmake and ninja on the path.
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = $null
if (Test-Path $vswhere) {
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
}
if (-not $vs) {
    $script:failures += 1
    Note 'FAILED  no Visual Studio with the C++ tools: run setup_machine.ps1 first'
    Finish
}
Import-Module (Join-Path $vs 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
foreach ($directory in 'C:\Program Files\Git\cmd', 'C:\Program Files\Python312') {
    if ((Test-Path $directory) -and ($env:Path -notlike ('*{0}*' -f $directory))) { $env:Path += ';{0}' -f $directory }
}

Note ('Quench check on {0}, {1}' -f $env:COMPUTERNAME, (Get-Date -Format 'yyyy-MM-dd HH:mm'))
Note ('Windows build {0}, {1} logical processors' -f [Environment]::OSVersion.Version.Build, [Environment]::ProcessorCount)
Get-CimInstance Win32_VideoController | ForEach-Object { Note ('adapter: {0}, driver {1}' -f $_.Name, $_.DriverVersion) }

# The driver's licence state (AWS's gaming driver reports "NVIDIA Cloud Gaming", "Licensed").
$smi = Join-Path $env:WINDIR 'System32\nvidia-smi.exe'
if (Test-Path $smi) {
    if (Invoke-Step 'nvidia-smi' $smi @('-q') 'nvidia-smi.txt' -TimeoutSeconds 120 -Quiet) {
        Select-StepLines 'nvidia-smi.txt' 'Product Name|License Status|Driver Version' |
            ForEach-Object { Note ('nvidia-smi: {0}' -f $_.Line.Trim()) }
    }
} else {
    Note 'nvidia-smi.exe is not in System32: no NVIDIA driver?'
}

# The source at $Ref, with the line endings of the repository (scenarios, JSON and shaders are read as they are).
Invoke-Step 'git config' 'git' @('config', '--global', 'core.autocrlf', 'false') 'git.log' -Quiet | Out-Null
if (-not (Test-Path (Join-Path $source '.git'))) {
    if (-not (Invoke-Step 'clone' 'git' @('clone', '--no-checkout', $Repository, $source) 'git-clone.log')) { Finish }
}
if (-not (Invoke-Step ('fetch {0}' -f $Ref) 'git' @('-C', $source, 'fetch', 'origin', $Ref) 'git-fetch.log')) { Finish }
if (-not (Invoke-Step 'checkout' 'git' @('-C', $source, 'checkout', '--force', '--detach', 'FETCH_HEAD') 'git-checkout.log')) { Finish }
if (Invoke-Step 'commit' 'git' @('-C', $source, 'log', '-1', '--format="%h %s"') 'commit.txt' -Quiet) {
    Note ('commit: {0}' -f (Get-Content -Path (Join-Path $out 'commit.txt') -TotalCount 1))
}

# Engine targets build with /W4 /WX unless -NoWerror.
$configure = @('--preset', 'windows-release')
if ($NoWerror) { $configure += '-DQUENCH_WERROR=OFF' }
# Two hours each at most (the first configure downloads the dependencies and builds the shader compiler): a build
# that hangs must not hold a rented machine up.
if (-not (Invoke-Step 'configure' 'cmake' $configure 'configure.log' $source -TimeoutSeconds 7200)) { Finish }
$built = Invoke-Step 'build' 'cmake' @('--build', '--preset', 'windows-release') 'build.log' $source `
    -TimeoutSeconds 7200
$warnings = @(Select-StepLines 'build.log' 'warning C\d+').Count
Note ('build: {0} compiler warning line(s)' -f $warnings)
if (-not $built) { Finish }

# ctest's last lines: "N% tests passed, F tests failed out of T".
function Note-Tests([string]$logName) {
    Select-StepLines $logName 'tests passed|tests failed out of|Not Run|\*\*\*Failed|\*\*\*Timeout' |
        Select-Object -First 40 | ForEach-Object { Note ('    {0}' -f $_.Line.Trim()) }
}

if (-not $SkipTests) {
    $graphical = '^(gpu|render|app|hello|demo)$'
    Invoke-Step 'headless tests' 'ctest' @('--preset', 'windows-release', '-j', [string][Environment]::ProcessorCount,
        '--timeout', '600', '-LE', $graphical) 'ctest-headless.log' $source | Out-Null
    Note-Tests 'ctest-headless.log'
    # The Direct3D 12 debug layer's messages come through SDL's log.
    $env:SDL_LOGGING = 'gpu=warn'
    Invoke-Step 'GPU, app and demo tests' 'ctest' @('--preset', 'windows-release', '-j', '2', '--timeout', '900',
        '-L', $graphical) 'ctest-gpu.log' $source | Out-Null
    Note-Tests 'ctest-gpu.log'
}

# The demo's smoke scenario with a capture, on the driver asked for, with the backend's validation. Its log names
# the adapter the app got: a software adapter there means that the NVIDIA driver is not in use.
$demoDirectory = Join-Path $source 'build\windows-release\examples\demo'
$demo = Join-Path $demoDirectory 'quench-demo.exe'
$forward = { param([string]$path) $path -replace '\\', '/' }
Invoke-Step 'demo smoke run' $demo @('--window', '960x540', '--frame-size', '960x540', '--audio-device', 'null',
    '--gpu-driver', $Driver, '--gpu-debug', '--script', (& $forward (Join-Path $source 'examples\demo\scenarios\smoke.txt')),
    '--capture', (& $forward (Join-Path $out 'smoke.png')), '--capture-at', '1.5') 'smoke.log' $demoDirectory `
    -TimeoutSeconds 900 | Out-Null
Select-StepLines 'smoke.log' 'app: GPU: |gpu: backend|scenario: .* passed|render: HDR' |
    ForEach-Object { Note ('    {0}' -f $_.Line.Trim()) }
if (Select-StepLines 'smoke.log' 'Basic Render Driver') {
    $script:failures += 1
    Note 'FAILED  the demo ran on Microsoft Basic Render Driver, the software adapter, not on the GPU'
}

# Every section measured for $BenchmarkSeconds, offscreen at 1080p with default settings: frames are not held to a
# display's refresh, so the numbers say what the machine can do, not what a player's screen would show.
if ($BenchmarkSeconds -gt 0) {
    $user = Join-Path $out 'benchmark'
    New-Item -ItemType Directory -Force -Path $user | Out-Null
    Invoke-Step 'demo benchmark' $demo @('--offscreen', '--frame-size', '1920x1080', '--audio-device', 'null',
        '--gpu-driver', $Driver, '--no-settings', '--user-dir', (& $forward $user), '--benchmark-all',
        [string]$BenchmarkSeconds) 'benchmark.log' $demoDirectory -TimeoutSeconds (900 + 60 * $BenchmarkSeconds) |
        Out-Null
    if (Test-Path (Join-Path $user 'benchmark.json')) { Note '    benchmark.json written' }
}

Finish
