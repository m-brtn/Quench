# Sets up a rented Windows machine with an NVIDIA GPU (an AWS EC2 G4dn, G5 or G6 instance with Windows Server 2022)
# to build and check Quench: OpenSSH with the instance's key pair, the Visual Studio Build Tools (MSVC, CMake, Ninja),
# Git, Python, the Direct3D 12 debug layer, AWS's NVIDIA gaming driver and a task that shuts an idle machine down.
#
# Run it once in an administrator's PowerShell, or paste it as the instance's user data between the lines
# <powershell> and </powershell>. It logs to C:\quench\setup.log, writes C:\quench\setup.done when it is through
# (with the steps that failed, if any) and reboots, which the driver needs. A step that fails does not stop the
# others. tools/windows/check.ps1 builds and checks the engine afterwards.
#
# Steps, costs and what has not been tried: docs/platforms.md, "A rented Windows machine with a GPU".
param(
    # Visual Studio 2026's Build Tools; https://aka.ms/vs/17/release/vs_buildtools.exe is Visual Studio 2022's.
    [string]$VsBootstrapper = 'https://aka.ms/vs/18/stable/vs_buildtools.exe',
    [string]$GitInstaller = 'https://github.com/git-for-windows/git/releases/download/v2.47.1.windows.1/Git-2.47.1-64-bit.exe',
    [string]$PythonInstaller = 'https://www.python.org/ftp/python/3.12.8/python-3.12.8-amd64.exe',
    # Minutes without a build, a test, a remote session or a busy processor before the machine shuts down; 0: never.
    [int]$IdleMinutes = 30,
    [switch]$NoDriver,
    [switch]$NoReboot
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue' # Invoke-WebRequest is many times slower with its progress bar
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$root = 'C:\quench'
$downloads = Join-Path $root 'downloads'
New-Item -ItemType Directory -Force -Path $root, $downloads | Out-Null
$log = Join-Path $root 'setup.log'
$failed = New-Object System.Collections.Generic.List[string]

function Log([string]$text) {
    $line = '{0} {1}' -f (Get-Date -Format 'HH:mm:ss'), $text
    Add-Content -Path $log -Value $line
    Write-Host $line
}

function Step([string]$name, [scriptblock]$body) {
    Log ('== {0}' -f $name)
    try {
        & $body
        Log ('ok: {0}' -f $name)
    } catch {
        $failed.Add($name)
        Log ('FAILED: {0}: {1}' -f $name, $_.Exception.Message)
    }
}

function Download([string]$url, [string]$file) {
    $path = Join-Path $downloads $file
    if (-not (Test-Path $path)) { Invoke-WebRequest -Uri $url -OutFile $path -UseBasicParsing }
    return $path
}

# Starts an installer and waits for it, $minutes at most: one that waits for a click nobody is there to give is
# stopped with what it started. The wait is for the installer itself, not for what it leaves running behind it.
function Run([string]$exe, [string[]]$arguments, [int[]]$accepted = @(0), [int]$minutes = 30) {
    $process = Start-Process -FilePath $exe -ArgumentList $arguments -PassThru
    try { $null = $process.Handle } catch { } # held from here on: the exit code can be read after the program ended
    if (-not $process.WaitForExit($minutes * 60000)) {
        & taskkill.exe /PID $process.Id /T /F | Out-Null
        throw ('{0} did not end within {1} minutes and was stopped' -f $exe, $minutes)
    }
    if ($accepted -notcontains $process.ExitCode) { throw ('{0} exited with {1}' -f $exe, $process.ExitCode) }
}

Log ('setup of {0}, Windows build {1}' -f $env:COMPUTERNAME, [Environment]::OSVersion.Version.Build)

# First, so that the rest can be followed over SSH: ssh -i <key>.pem Administrator@<address>, then
# Get-Content C:\quench\setup.log -Wait
Step 'OpenSSH server' {
    $capability = Get-WindowsCapability -Online -Name 'OpenSSH.Server*' | Select-Object -First 1
    if ($capability -and $capability.State -ne 'Installed') {
        Add-WindowsCapability -Online -Name $capability.Name | Out-Null
    }
    Set-Service -Name sshd -StartupType Automatic
    Start-Service -Name sshd # the first start writes C:\ProgramData\ssh
    if (-not (Get-NetFirewallRule -Name 'quench-sshd' -ErrorAction SilentlyContinue)) {
        New-NetFirewallRule -Name 'quench-sshd' -DisplayName 'OpenSSH server (Quench)' -Direction Inbound `
            -Protocol TCP -LocalPort 22 -Action Allow | Out-Null
    }
    if (-not (Test-Path 'HKLM:\SOFTWARE\OpenSSH')) { New-Item -Path 'HKLM:\SOFTWARE\OpenSSH' | Out-Null }
    New-ItemProperty -Path 'HKLM:\SOFTWARE\OpenSSH' -Name DefaultShell -PropertyType String -Force `
        -Value (Join-Path $env:WINDIR 'System32\WindowsPowerShell\v1.0\powershell.exe') | Out-Null

    # The public key of the instance's key pair, from EC2's metadata service (IMDSv2), for the administrators.
    $token = Invoke-RestMethod -Method Put -Uri 'http://169.254.169.254/latest/api/token' -TimeoutSec 5 `
        -Headers @{ 'X-aws-ec2-metadata-token-ttl-seconds' = '300' }
    $key = Invoke-RestMethod -Uri 'http://169.254.169.254/latest/meta-data/public-keys/0/openssh-key' -TimeoutSec 5 `
        -Headers @{ 'X-aws-ec2-metadata-token' = $token }
    $keys = Join-Path $env:ProgramData 'ssh\administrators_authorized_keys'
    Set-Content -Path $keys -Value $key.Trim() -Encoding ascii
    # Only the Administrators group and SYSTEM (by SID): sshd ignores the file otherwise.
    & icacls.exe $keys /inheritance:r /grant '*S-1-5-32-544:F' /grant '*S-1-5-18:F' | Out-Null

    # Keys only. The first value of a keyword counts in sshd_config, so the line goes to the top.
    $config = Join-Path $env:ProgramData 'ssh\sshd_config'
    $lines = @(Get-Content -Path $config)
    if ($lines -notcontains 'PasswordAuthentication no') {
        Set-Content -Path $config -Value (@('PasswordAuthentication no') + $lines) -Encoding ascii
    }
    Restart-Service -Name sshd
}

# A machine nobody uses costs its hourly price: every 5 minutes the task counts an idle check, and shuts the machine
# down after $IdleMinutes of them in a row. An instance whose shutdown behaviour is "stop" then costs its disk only.
# Before the installers, so that a setup that hangs in one of them ends in a shutdown too, not in a month's bill.
if ($IdleMinutes -gt 0) {
    Step 'Idle shutdown task' {
        $script = Join-Path $root 'idle.ps1'
        Set-Content -Path $script -Encoding ascii -Value @'
param([int]$Minutes = 30)
$count = 'C:\quench\idle.count'
$busy = @(Get-Process -Name cl, link, ninja, cmake, ctest, git, python, msiexec, 'vs_*', 'setup*', 'quench*', 'hello*' `
    -ErrorAction SilentlyContinue).Count -gt 0
$ssh = @(Get-Process -Name sshd -ErrorAction SilentlyContinue).Count -gt 1 # the service is one, a session adds more
$desktop = [bool]((& quser.exe 2>$null) -match 'Active')
# Above one busy core of four (25%): Windows' own background work after a start does not count as use.
$load = (Get-CimInstance Win32_Processor | Measure-Object -Property LoadPercentage -Average).Average
if ($busy -or $ssh -or $desktop -or $load -gt 30) { Set-Content -Path $count -Value 0; exit }
$checks = 1 + [int](Get-Content -Path $count -ErrorAction SilentlyContinue | Select-Object -First 1)
Set-Content -Path $count -Value $checks
if ($checks * 5 -ge $Minutes) {
    Set-Content -Path $count -Value 0
    & shutdown.exe /s /t 60 /c 'Quench: the machine was idle'
}
'@
        $action = New-ScheduledTaskAction -Execute 'powershell.exe' `
            -Argument ('-NoProfile -ExecutionPolicy Bypass -File "{0}" -Minutes {1}' -f $script, $IdleMinutes)
        $trigger = New-ScheduledTaskTrigger -Once -At (Get-Date).AddMinutes(15) -RepetitionInterval (New-TimeSpan -Minutes 5)
        Register-ScheduledTask -TaskName 'QuenchIdleShutdown' -Action $action -Trigger $trigger -User 'SYSTEM' `
            -RunLevel Highest -Force | Out-Null
    }
}

# The C++ workload with its recommended parts: MSVC, the Windows SDK, CMake and Ninja (the developer shell that
# check.ps1 enters puts them on the path). About 15 minutes.
Step 'Visual Studio Build Tools' {
    $exe = Download $VsBootstrapper 'vs_buildtools.exe'
    Run $exe @('--quiet', '--wait', '--norestart', '--nocache', '--add', 'Microsoft.VisualStudio.Workload.VCTools',
        '--includeRecommended') @(0, 3010) 90 # 3010: done, a reboot is needed
}

Step 'Git' {
    $exe = Download $GitInstaller 'git-setup.exe'
    Run $exe @('/VERYSILENT', '/NORESTART', '/NOCANCEL', '/SP-')
}

# The build runs the scripts of tools/assets/ (find_package(Python3)).
Step 'Python' {
    $exe = Download $PythonInstaller 'python-setup.exe'
    Run $exe @('/quiet', 'InstallAllUsers=1', 'PrependPath=1', 'Include_test=0', 'Include_launcher=0')
}

# Windows' Graphics Tools: SDL GPU's debug mode turns the layer on in the GPU tests and in --gpu-debug runs.
Step 'Direct3D 12 debug layer' {
    $name = 'Tools.Graphics.DirectX~~~~0.0.1.0'
    if ((Get-WindowsCapability -Online -Name $name).State -ne 'Installed') {
        Add-WindowsCapability -Online -Name $name | Out-Null
    }
}

# AWS's steps: https://docs.aws.amazon.com/AWSEC2/latest/UserGuide/nvidia-gaming-driver.html (read 2026-12-04).
# The bucket answers only to AWS credentials: the instance needs a role with the AmazonS3ReadOnlyAccess policy.
# Without this driver the GPU has no Direct3D: Windows then offers only its software adapter.
if (-not $NoDriver) {
    Step 'NVIDIA gaming driver' {
        $objects = @(Get-S3Object -BucketName 'nvidia-gaming' -KeyPrefix 'windows/latest' -Region us-east-1 |
            Where-Object { $_.Size -ne 0 })
        Log ('driver files: {0}' -f (($objects | ForEach-Object { $_.Key }) -join ', '))
        $packages = @($objects | Where-Object { $_.Key -match '\.(exe|zip)$' })
        if ($packages.Count -eq 0) { throw 'no .exe or .zip under s3://nvidia-gaming/windows/latest' }
        $build = [Environment]::OSVersion.Version.Build
        $wanted = if ($build -ge 26100) { 'server2025' } elseif ($build -ge 20348) { 'server2022' } else { 'server2019' }
        $object = $packages | Where-Object { $_.Key -match $wanted } | Select-Object -First 1
        if (-not $object) { $object = $packages[0] }
        $installer = Join-Path $downloads (Split-Path $object.Key -Leaf)
        Copy-S3Object -BucketName 'nvidia-gaming' -Key $object.Key -LocalFile $installer -Region us-east-1 | Out-Null
        if ($installer -like '*.zip') {
            # The package inside is the archive's largest program.
            $unpacked = Join-Path $downloads 'driver'
            Expand-Archive -Path $installer -DestinationPath $unpacked -Force
            $inside = Get-ChildItem -Path $unpacked -Recurse -Filter '*.exe' | Sort-Object Length -Descending |
                Select-Object -First 1
            if (-not $inside) { throw ('no program in {0}' -f $installer) }
            $installer = $inside.FullName
        }
        Log ('installing {0} ({1})' -f $object.Key, $installer)

        # NVIDIA documents "setup.exe -s -n" (silent, no reboot); that the downloaded package hands the switches on
        # to its setup.exe is not tried. The package unpacks itself and starts that setup.exe: the wait is for both,
        # 20 minutes at most. The exit code is logged, the driver's registry key decides.
        $process = Start-Process -FilePath $installer -ArgumentList '-s', '-n' -PassThru
        try { $null = $process.Handle } catch { }
        $deadline = (Get-Date).AddMinutes(20)
        while ((Get-Date) -lt $deadline -and
               (-not $process.HasExited -or (Get-Process -Name setup -ErrorAction SilentlyContinue))) {
            Start-Sleep -Seconds 5
        }
        if ($process.HasExited) {
            Log ('the installer exited with {0}' -f $process.ExitCode)
        } else {
            & taskkill.exe /PID $process.Id /T /F | Out-Null
            Log 'the installer did not end within 20 minutes and was stopped'
        }
        Get-Process -Name setup -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
        $service = 'HKLM:\SYSTEM\CurrentControlSet\Services\nvlddmkm'
        if (-not (Test-Path $service)) {
            throw ('the driver is not installed: run {0} by hand (Remote Desktop), then the lines after it here' -f $installer)
        }

        # The licence: a registry value (drivers from 527.27 on) and a certificate that goes with the version. The
        # key is the driver's own: it is made only where the driver has not, and never replaced.
        if (-not (Test-Path "$service\Global")) { New-Item -Path "$service\Global" | Out-Null }
        New-ItemProperty -Path "$service\Global" -Name 'vGamingMarketplace' -PropertyType DWord -Value 2 -Force | Out-Null
        $certificate = 'GridSwCert_2026_03_02.cert' # 591.59 and later
        if ($object.Key -match '(\d{3})\.(\d{2})') {
            $version = [int]$Matches[1] * 100 + [int]$Matches[2]
            if ($version -lt 57680) { $certificate = 'GridSwCertWindows_2024_02_22.cert' }
            elseif ($version -lt 59159) { $certificate = 'GridSwCertWindows_2025_07_01.cert' }
            Log ('driver {0}.{1}, certificate {2}' -f $Matches[1], $Matches[2], $certificate)
        } else {
            Log ('no version in the file name: certificate {0}; AWS lists which goes with which' -f $certificate)
        }
        Invoke-WebRequest -UseBasicParsing -OutFile (Join-Path $env:PUBLIC 'Documents\GridSwCert.txt') `
            -Uri ('https://nvidia-gaming.s3.amazonaws.com/GridSwCert-Archive/{0}' -f $certificate)
    }
}

$summary =if ($failed.Count -eq 0) { 'every step passed' } else { 'FAILED: {0}' -f ($failed -join ', ') }
Log ('setup done: {0}' -f $summary)
Set-Content -Path (Join-Path $root 'setup.done') -Value $summary -Encoding ascii
if (-not $NoReboot) {
    Log 'rebooting in 15 seconds'
    & shutdown.exe /r /t 15 /c 'Quench: setup done'
}
