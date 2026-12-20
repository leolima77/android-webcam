# Installs the Android webcam source on Windows 10 22H2 x64 (build 19045).
# Usage (from windows-receiver, PowerShell):
#   .\install.ps1 [-DriverDir .\build\driver] [-DevconPath "C:\...\devcon.exe"]
# The driver directory must hold SimpleMediaSourceDriver.inf, simplemediasourcedriver.cat,
# SimpleMediaSourceDriver.dll and webcam-source.dll. The catalog must be signed by a certificate
# the machine trusts (see README). Elevation is requested once; failures roll the install back.

[CmdletBinding()]
param(
    [string]$DriverDir,
    [string]$DevconPath = "${env:ProgramFiles(x86)}\Windows Kits\10\Tools\10.0.26100.0\x64\devcon.exe"
)

$ErrorActionPreference = 'Stop'
if (-not $DriverDir) { $DriverDir = Join-Path $PSScriptRoot 'build\driver' }
$hardwareId = 'root\SimpleMediaSource'
$logDir = Join-Path $env:ProgramData 'AndroidWebcam'
$log = Join-Path $logDir 'install.log'

function Write-Log([string]$text) {
    New-Item -ItemType Directory -Force $logDir | Out-Null
    Add-Content -Path $log -Value ("{0} {1}" -f (Get-Date -Format s), $text)
    Write-Host $text
}

function Test-Admin {
    $principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Get-ProductPackages {
    $text = (& pnputil /enum-drivers 2>&1 | Out-String)
    return [regex]::Matches($text, 'Published Name:\s+(oem\d+\.inf)\s+Original Name:\s+simplemediasourcedriver\.inf') |
        ForEach-Object { $_.Groups[1].Value }
}

if (-not (Test-Admin)) {
    $elevateArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"",
              '-DriverDir', "`"$DriverDir`"", '-DevconPath', "`"$DevconPath`"")
    Start-Process powershell -Verb RunAs -Wait -ArgumentList $elevateArgs
    exit $LASTEXITCODE
}

try {
    $build = (Get-CimInstance Win32_OperatingSystem).BuildNumber
    if ($build -ne '19045') { throw "Windows 10 22H2 (build 19045) is required; found build $build." }
    if ((Get-CimInstance Win32_OperatingSystem).OSArchitecture -notmatch '64') { throw 'x64 Windows is required.' }

    foreach ($file in 'SimpleMediaSourceDriver.inf', 'simplemediasourcedriver.cat', 'SimpleMediaSourceDriver.dll', 'webcam-source.dll') {
        if (-not (Test-Path (Join-Path $DriverDir $file))) { throw "Missing $file in $DriverDir." }
    }
    if (-not (Test-Path $DevconPath)) { throw "devcon.exe not found at $DevconPath (pass -DevconPath)." }

    $adb = Join-Path $env:LOCALAPPDATA 'Android\platform-tools\adb.exe'
    if (-not (Test-Path $adb) -and -not (Get-Command adb -ErrorAction SilentlyContinue)) {
        Write-Log 'Warning: adb not found. The phone cannot be reached until platform-tools are installed.'
    }

    $existing = @(Get-ProductPackages)
    if ($existing.Count -gt 0) { throw "Product package already installed ($($existing -join ', ')). Run uninstall.ps1 first." }

    $inf = Join-Path $DriverDir 'SimpleMediaSourceDriver.inf'
    Write-Log '--- pnputil /add-driver /install'
    $add = (& pnputil /add-driver $inf /install 2>&1 | Out-String)
    Write-Log $add
    $published = @(Get-ProductPackages)
    if ($published.Count -eq 0) { throw 'pnputil did not publish the package.' }

    Write-Log "--- devcon install $hardwareId"
    $dc = (& $DevconPath install $inf $hardwareId 2>&1 | Out-String)
    Write-Log $dc
    $status = (& $DevconPath status $hardwareId 2>&1 | Out-String)
    Write-Log $status
    if ($status -notmatch 'running') { throw 'The device did not start.' }

    Write-Log 'Installed. The camera appears as "SimpleMediaSource Capture Source".'
    exit 0
} catch {
    Write-Log ('ERROR: ' + $_.Exception.Message)
    Write-Log '--- rollback'
    try {
        & $DevconPath remove $hardwareId 2>&1 | Out-Null
        foreach ($package in @(Get-ProductPackages)) { & pnputil /delete-driver $package /uninstall /force 2>&1 | Out-Null }
    } catch {
        Write-Log ('Rollback incomplete: ' + $_.Exception.Message)
    }
    exit 1
}


