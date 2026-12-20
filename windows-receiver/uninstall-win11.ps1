<#
.SYNOPSIS
  Removes the "Webcam Android" system camera installed by install-win11.ps1 (Windows 11).

.DESCRIPTION
  Runs `virtual-camera.exe remove` (removes the camera and the HKLM CLSID registration), then deletes
  the installed files. Only the product's own camera, registry key and files are touched. Asks for
  elevation once and logs to %ProgramData%\AndroidWebcam\uninstall-win11.log (the log is kept).

  If a camera app is using the camera the DLL is locked; the FrameServer service is then stopped
  (it restarts on demand) so the files can be deleted.

.PARAMETER InstallDir
  Where the files were installed. Default: C:\Program Files\AndroidWebcam.

.PARAMETER SourceDir
  Fallback folder for virtual-camera.exe if it is no longer in InstallDir. Default: .\build.

.PARAMETER DryRun
  Prints the current state and what would be removed. Changes nothing and does not ask for elevation.
#>
[CmdletBinding()]
param(
    [string]$InstallDir = (Join-Path $env:ProgramFiles 'AndroidWebcam'),
    [string]$SourceDir,
    [switch]$DryRun
)

$ErrorActionPreference = 'Stop'
if (-not $SourceDir) { $SourceDir = Join-Path $PSScriptRoot 'build' }
$cameraPrefix = 'Webcam Android'
$cameraRegKey = 'HKLM:\SOFTWARE\AndroidWebcam'
$cameraNameValue = 'CameraName'
$clsidKey = 'HKLM:\SOFTWARE\Classes\CLSID\{A3F1C2D4-7B6E-4F09-8C2A-51D9E4B7F063}'
$logDir = Join-Path $env:ProgramData 'AndroidWebcam'
$log = Join-Path $logDir 'uninstall-win11.log'

function Write-Log([string]$text) {
    if (-not $DryRun) {
        New-Item -ItemType Directory -Force $logDir | Out-Null
        Add-Content -Path $log -Value ("{0} {1}" -f (Get-Date -Format s), $text)
    }
    Write-Host $text
}

function Test-Admin {
    $principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Get-CameraNames {
    Add-Type -AssemblyName System.Runtime.WindowsRuntime
    [void][Windows.Devices.Enumeration.DeviceInformation, Windows.Devices.Enumeration, ContentType = WindowsRuntime]
    $operation = [Windows.Devices.Enumeration.DeviceInformation]::FindAllAsync([Windows.Devices.Enumeration.DeviceClass]::VideoCapture)
    $asTask = [System.WindowsRuntimeSystemExtensions].GetMethods() |
        Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' } |
        Select-Object -First 1
    $task = $asTask.MakeGenericMethod([Windows.Devices.Enumeration.DeviceInformationCollection]).Invoke($null, @($operation))
    $task.Wait()
    return @($task.Result | ForEach-Object { $_.Name })
}

function Test-CameraPresent { return [bool](@(Get-CameraNames) | Where-Object { $_ -like "$cameraPrefix*" }) }

# Camera name written by install-win11.ps1: "Webcam Android" or "Webcam Android (<phone model>)".
function Get-StoredCameraName {
    try { return [string](Get-ItemProperty -Path $cameraRegKey -Name $cameraNameValue -ErrorAction Stop).$cameraNameValue }
    catch { return '' }
}

function Invoke-Tool([string]$exe, [string]$arguments) {
    $output = & cmd.exe /c "`"$exe`" $arguments 2>&1"
    return [pscustomobject]@{ ExitCode = $LASTEXITCODE; Output = ($output -join [Environment]::NewLine) }
}

# Stops the FrameServer service (it restarts on demand), retrying because a client such as Teams, the
# Camera app or a browser holding the camera can make a single stop attempt fail or time out.
function Stop-FrameServer {
    for ($attempt = 1; $attempt -le 5; $attempt++) {
        if ((Get-Service FrameServer).Status -eq 'Stopped') { return }
        try { Stop-Service FrameServer -Force -ErrorAction Stop }
        catch { Write-Log "FrameServer stop attempt $attempt failed: $($_.Exception.Message)" }
        try { (Get-Service FrameServer).WaitForStatus('Stopped', [TimeSpan]::FromSeconds(10)) } catch { }
        if ((Get-Service FrameServer).Status -eq 'Stopped') { return }
        Start-Sleep -Seconds 2
    }
    throw 'Could not stop the FrameServer service. Close the apps that use the camera (Camera, Teams, Zoom, browsers) and run this again.'
}

# Deletes a file, stopping the FrameServer service once if it is locked by it.
function Remove-Installed([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return }
    try {
        Remove-Item -LiteralPath $path -Force -ErrorAction Stop
    } catch [System.IO.IOException], [System.UnauthorizedAccessException] {
        Write-Log "'$path' is in use; stopping the FrameServer service (it restarts on demand)."
        Stop-FrameServer
        Remove-Item -LiteralPath $path -Force -ErrorAction Stop
    }
}

if (-not $DryRun -and -not (Test-Admin)) {
    $before = if (Test-Path $log) { @(Get-Content $log).Count } else { 0 }
    $elevateArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"",
                     '-InstallDir', "`"$InstallDir`"", '-SourceDir', "`"$SourceDir`"")
    Write-Host 'Asking for elevation (one UAC prompt)...'
    $child = Start-Process powershell -Verb RunAs -Wait -PassThru -ArgumentList $elevateArgs
    if (Test-Path $log) { Get-Content $log | Select-Object -Skip $before | ForEach-Object { Write-Host $_ } }
    exit $child.ExitCode
}

$installedDll = Join-Path $InstallDir 'webcam-source.dll'
$installedTool = Join-Path $InstallDir 'virtual-camera.exe'
$fallbackTool = Join-Path $SourceDir 'virtual-camera.exe'

try {
    $tool = if (Test-Path -LiteralPath $installedTool) { $installedTool } elseif (Test-Path -LiteralPath $fallbackTool) { $fallbackTool } else { $null }
    $registered = Test-Path $clsidKey
    $present = Test-CameraPresent
    $storedName = Get-StoredCameraName
    # The stored name is the one created by the last install; the bare prefix covers installs made before
    # the name could carry the phone model.
    $namesToRemove = @($storedName, $cameraPrefix) | Where-Object { $_ } | Select-Object -Unique
    Write-Log ("State: CLSID registered: {0}; camera listed: {1}; tool: {2}; stored name: '{3}'" -f $registered, $present, $(if ($tool) { $tool } else { 'not found' }), $storedName)

    if (-not $registered -and -not $present -and -not (Test-Path -LiteralPath $InstallDir)) {
        Write-Log 'Nothing to remove.'
        exit 0
    }
    if ($DryRun) {
        Write-Host ''
        Write-Host 'Dry run: nothing was changed. A real run would:'
        Write-Host "  1. run: virtual-camera.exe remove (camera: $($namesToRemove -join ', '); removes the camera and the HKLM CLSID)"
        Write-Host "  2. delete the CLSID key if it is still there"
        Write-Host "  3. delete webcam-source.dll and virtual-camera.exe from $InstallDir (and the folder if empty)"
        exit 0
    }
    if (($registered -or $present) -and -not $tool) {
        throw "virtual-camera.exe was not found in $InstallDir or $SourceDir, so the camera cannot be removed cleanly. Build it (build.cmd) or restore it and retry."
    }

    if ($tool) {
        foreach ($name in $namesToRemove) {
            Write-Log "--- virtual-camera.exe remove `"$name`""
            $result = Invoke-Tool $tool "remove `"$name`""
            Write-Log $result.Output
            # remove fails if that name's camera was already gone; try the next candidate and carry on with
            # the idempotent cleanup below.
            if (-not (Test-CameraPresent)) { break }
        }
        if (Test-CameraPresent) { Write-Log 'The camera is still listed after remove; continuing with the cleanup.' }
    }
    if (Test-Path $clsidKey) {
        Remove-Item -Recurse -Force $clsidKey
        Write-Log 'Removed the CLSID registration.'
    }
    try { Remove-ItemProperty -Path $cameraRegKey -Name $cameraNameValue -ErrorAction Stop } catch { }
    foreach ($file in $installedDll, "$installedDll.bak", $installedTool) { Remove-Installed $file }
    if ((Test-Path -LiteralPath $InstallDir) -and -not (Get-ChildItem -LiteralPath $InstallDir -Force)) {
        Remove-Item -LiteralPath $InstallDir -Force
    }

    if (Test-Path $clsidKey) { throw 'The CLSID registration is still present.' }
    $deadline = (Get-Date).AddSeconds(15)
    while ((Test-CameraPresent) -and (Get-Date) -lt $deadline) { Start-Sleep -Seconds 1 }
    if (Test-CameraPresent) { throw "A '$cameraPrefix' camera is still listed." }

    Write-Log 'Uninstalled.'
    exit 0
} catch {
    Write-Log ('ERROR: ' + $_.Exception.Message)
    exit 1
}
