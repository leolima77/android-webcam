# Removes the Android webcam source from Windows 10 22H2 x64.
# Only the device node and the SimpleMediaSource driver packages are removed.
# Usage (from windows-receiver, PowerShell): .\uninstall.ps1 [-DevconPath "C:\...\devcon.exe"]

[CmdletBinding()]
param(
    [string]$DevconPath = "${env:ProgramFiles(x86)}\Windows Kits\10\Tools\10.0.26100.0\x64\devcon.exe"
)

$ErrorActionPreference = 'Stop'
$hardwareId = 'root\SimpleMediaSource'
$productClsid = 'HKLM:\SOFTWARE\Classes\CLSID\{a3f1c2d4-7b6e-4f09-8c2a-51d9e4b7f063}'
$logDir = Join-Path $env:ProgramData 'AndroidWebcam'
$log = Join-Path $logDir 'uninstall.log'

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
    $elevateArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"", '-DevconPath', "`"$DevconPath`"")
    Start-Process powershell -Verb RunAs -Wait -ArgumentList $elevateArgs
    exit $LASTEXITCODE
}

try {
    if (Test-Path $DevconPath) {
        Write-Log "--- devcon remove $hardwareId"
        Write-Log ((& $DevconPath remove $hardwareId 2>&1) | Out-String)
    } else {
        Write-Log "devcon not found at $DevconPath; removing packages only."
    }
    foreach ($package in @(Get-ProductPackages)) {
        Write-Log "--- pnputil /delete-driver $package /uninstall /force"
        Write-Log ((& pnputil /delete-driver $package /uninstall /force 2>&1) | Out-String)
    }
    if (Test-Path $productClsid) {
        Remove-Item -Recurse -Force $productClsid
        Write-Log 'Removed leftover CLSID registration.'
    }
    $left = @(Get-ProductPackages)
    if ($left.Count -gt 0) { throw "Packages still present: $($left -join ', ')" }
    Write-Log 'Uninstalled.'
    exit 0
} catch {
    Write-Log ('ERROR: ' + $_.Exception.Message)
    exit 1
}

