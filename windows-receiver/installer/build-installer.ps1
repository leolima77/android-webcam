<#
.SYNOPSIS
  Builds dist\WebcamAndroid-Setup-<version>.exe (Inno Setup 6) from a fresh build of the binaries.

.DESCRIPTION
  1. runs windows-receiver\build.cmd (skip with -SkipBuild);
  2. locates the Android platform-tools folder (-PlatformTools, else the adb of a running adb server, else
     adb.exe on PATH) and checks adb.exe, AdbWinApi.dll, AdbWinUsbApi.dll and NOTICE.txt against the SHA-256
     values pinned below, which are also listed in THIRD_PARTY_NOTICES.txt. Anything else is refused unless
     -AllowUnpinnedAdb is passed (then update both lists);
  3. runs ISCC.exe.

  Nothing is installed or changed on this machine. Output goes to dist\ (git-ignored).

  Signing (optional). Without a certificate the EXE is unsigned and Windows shows an unknown publisher and a
  SmartScreen warning. To sign the installer and its uninstaller, set before running:
      $env:WEBCAM_SIGN_THUMBPRINT    = '<SHA-1 thumbprint of a code-signing certificate in the certificate store>'
      $env:WEBCAM_SIGN_TIMESTAMP_URL = 'http://timestamp.digicert.com'   # optional; this is the default
  signtool.exe (Windows SDK) must be available. This path has NOT been exercised: no certificate exists yet.

.EXAMPLE
  .\installer\build-installer.ps1
#>
[CmdletBinding()]
param(
    [string]$Version = '0.1.0',
    [string]$PlatformTools,
    [switch]$SkipBuild,
    [switch]$AllowUnpinnedAdb
)

$ErrorActionPreference = 'Stop'

# Semver: MAJOR.MINOR.PATCH with an optional -prerelease suffix (no build metadata). The numeric part feeds the
# Windows file version, whose fields are 16-bit.
if ($Version -notmatch '^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(-[0-9A-Za-z.-]+)?$') { throw "Version '$Version' is not a semantic version (X.Y.Z or X.Y.Z-suffix)." }
$numericVersion = ($Version -split '-')[0]
foreach ($part in $numericVersion -split '\.') { if ([int64]$part -gt 65535) { throw "Version part $part exceeds 65535 (Windows file version limit)." } }
$root = Split-Path -Parent $PSScriptRoot        # windows-receiver
$pinned = [ordered]@{
    'adb.exe'          = '850DE62FF164027A78F23F4FF3E38B1C0B697D84B3271E72F27C345AAC02BB5A'
    'AdbWinApi.dll'    = '440711D973A1BEC0AA50BA6CC9092C6B20FCC9CABBD96774630EF1EAA3F93E9F'
    'AdbWinUsbApi.dll' = 'FBDD4B8E9646DF7C8BFBEFAE742727FEB0EC23A364C33885DE62DAB86AF902A5'
    'NOTICE.txt'       = '50BA5419A9E1F9E1236DEC2AABB18C0A179D225E29155567C9B0BAF2FC94A302'
}

if (-not $SkipBuild) {
    Write-Host '--- build.cmd'
    & cmd.exe /c "`"$root\build.cmd`""
    if ($LASTEXITCODE -ne 0) { throw 'build.cmd failed.' }
}
foreach ($file in 'webcam-source.dll', 'virtual-camera.exe', 'adb-forward-launcher.exe') {
    if (-not (Test-Path (Join-Path $root "build\$file"))) { throw "build\$file is missing; run without -SkipBuild." }
}

# --- adb ---
if (-not $PlatformTools) {
    $server = Get-CimInstance Win32_Process -Filter "Name='adb.exe'" | Where-Object { $_.ExecutablePath } | Select-Object -First 1
    if ($server) { $PlatformTools = Split-Path -Parent $server.ExecutablePath }
    elseif (Get-Command adb.exe -ErrorAction SilentlyContinue) { $PlatformTools = Split-Path -Parent (Get-Command adb.exe).Source }
}
if (-not $PlatformTools -or -not (Test-Path (Join-Path $PlatformTools 'adb.exe'))) {
    throw 'Android platform-tools were not found. Pass -PlatformTools <folder> (winget: Google.PlatformTools).'
}
$PlatformTools = (Resolve-Path $PlatformTools).Path
foreach ($name in $pinned.Keys) {
    $path = Join-Path $PlatformTools $name
    if (-not (Test-Path $path)) { throw "$path is missing." }
    $hash = (Get-FileHash $path -Algorithm SHA256).Hash
    if ($hash -ne $pinned[$name]) {
        $message = "$name in $PlatformTools has SHA-256 $hash, not the pinned $($pinned[$name])."
        if ($AllowUnpinnedAdb) { Write-Warning "$message Packaging it anyway; update the pins and THIRD_PARTY_NOTICES.txt." }
        else { throw "$message Use platform-tools 37.0.4, or pass -AllowUnpinnedAdb and update the pins." }
    }
}
$adbSignature = Get-AuthenticodeSignature (Join-Path $PlatformTools 'adb.exe')
if ($adbSignature.Status -ne 'Valid') { throw "adb.exe does not carry a valid signature ($($adbSignature.Status))." }
Write-Host "adb: $PlatformTools (signature valid, hashes match the pins)"

# --- Inno Setup ---
$iscc = @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
          "$env:ProgramFiles\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { throw 'Inno Setup 6 (ISCC.exe) was not found. Install it (winget: JRSoftware.InnoSetup).' }

$arguments = @("/DAppVersion=$Version", "/DNumericVersion=$numericVersion", "/DAdbDir=$PlatformTools", "/DBuildDir=$root\build")
if ($env:WEBCAM_SIGN_THUMBPRINT) {
    $signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Recurse -Filter signtool.exe -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -match '\\x64\\' } | Sort-Object FullName -Descending | Select-Object -First 1
    if (-not $signtool) { throw 'WEBCAM_SIGN_THUMBPRINT is set but signtool.exe was not found (Windows SDK).' }
    $timestamp = if ($env:WEBCAM_SIGN_TIMESTAMP_URL) { $env:WEBCAM_SIGN_TIMESTAMP_URL } else { 'http://timestamp.digicert.com' }
    $arguments += '/DSigned=1'
    $arguments += "/Ssign=`"$($signtool.FullName)`" sign /sha1 $env:WEBCAM_SIGN_THUMBPRINT /fd SHA256 /tr $timestamp /td SHA256 /d `$qWebcam Android`$q `$f"
    Write-Host "Signing with certificate $env:WEBCAM_SIGN_THUMBPRINT"
} else {
    Write-Warning 'No WEBCAM_SIGN_THUMBPRINT: the installer will be UNSIGNED (unknown publisher, SmartScreen warning).'
}

Write-Host '--- ISCC'
Push-Location $PSScriptRoot
try { & $iscc @arguments 'WebcamAndroid.iss'; if ($LASTEXITCODE -ne 0) { throw "ISCC failed with exit code $LASTEXITCODE." } }
finally { Pop-Location }

$output = Join-Path (Split-Path -Parent $root) "dist\WebcamAndroid-Setup-$Version.exe"
if (-not (Test-Path $output)) { throw "Expected output $output was not produced." }
$item = Get-Item $output
Write-Host ("Built {0} ({1:N1} MB)" -f $item.FullName, ($item.Length / 1MB))
Write-Host ("SHA-256 {0}" -f (Get-FileHash $output -Algorithm SHA256).Hash)
