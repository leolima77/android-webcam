<#
.SYNOPSIS
  Installs the "Webcam Android" system camera on Windows 11 x64 (build 22000 or later).

.DESCRIPTION
  Copies webcam-source.dll and virtual-camera.exe to a folder the Frame Server (a service) can read,
  then runs `virtual-camera.exe install`, which registers the source's CLSID in HKLM and creates a
  system-lifetime software camera with MFCreateVirtualCamera. No driver package is involved.

  Camera name: "Webcam Android (<model>)" when exactly one authorized phone is connected and its model can
  be read with adb at install time, otherwise "Webcam Android". The chosen name is stored in
  HKLM\SOFTWARE\AndroidWebcam (CameraName) so uninstall and the next upgrade know it. Windows keys a
  virtual camera by its parameters, including the name, so renaming removes the old camera first; an
  upgrade that fails after that removes the new camera and restores the old name.

  Run it from a normal PowerShell prompt: it asks for elevation once. Everything it does is logged to
  %ProgramData%\AndroidWebcam\install-win11.log. If a step fails it rolls back: it removes the camera
  and the registration, and restores the previous DLL when this was an upgrade.

  Upgrading is safe to repeat. The Frame Server keeps the DLL loaded while a camera app is using it;
  if the copy is blocked, the installer stops the FrameServer service (it restarts on demand) and retries.

  This is the Windows 11 path. Windows 10 22H2 uses install.ps1 (PnP/UMDF package), which this does not touch.

.PARAMETER SourceDir
  Folder holding webcam-source.dll and virtual-camera.exe. Default: .\build (run build.cmd first).

.PARAMETER InstallDir
  Where the files are installed. Default: C:\Program Files\AndroidWebcam. Must not be a user profile folder.

.PARAMETER CameraName
  Full camera name; must start with "Webcam Android". Default: "Webcam Android (<phone model>)" when one
  authorized phone is connected, otherwise "Webcam Android".

.PARAMETER AdbDir
  Folder holding adb.exe, AdbWinApi.dll and AdbWinUsbApi.dll (the installer passes its bundled adb here).
  When omitted, the adb of a running server or the adb on PATH is used, if any.

.PARAMETER DryRun
  Checks the prerequisites and prints the current state and what would be done. Changes nothing and
  does not ask for elevation.

.EXAMPLE
  .\install-win11.ps1 -DryRun
.EXAMPLE
  .\install-win11.ps1
#>
[CmdletBinding()]
param(
    [string]$SourceDir,
    [string]$InstallDir = (Join-Path $env:ProgramFiles 'AndroidWebcam'),
    [string]$CameraName,
    [string]$AdbDir,
    [switch]$DryRun
)

$ErrorActionPreference = 'Stop'
if (-not $SourceDir) { $SourceDir = Join-Path $PSScriptRoot 'build' }
$cameraPrefix = 'Webcam Android'
$cameraRegKey = 'HKLM:\SOFTWARE\AndroidWebcam'
$cameraNameValue = 'CameraName'
$clsidKey = 'HKLM:\SOFTWARE\Classes\CLSID\{A3F1C2D4-7B6E-4F09-8C2A-51D9E4B7F063}'
$logDir = Join-Path $env:ProgramData 'AndroidWebcam'
$log = Join-Path $logDir 'install-win11.log'
$dllName = 'webcam-source.dll'
$toolName = 'virtual-camera.exe'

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

# Names of the video capture devices Windows currently enumerates (virtual cameras included).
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

function Get-StoredCameraName {
    try { return [string](Get-ItemProperty -Path $cameraRegKey -Name $cameraNameValue -ErrorAction Stop).$cameraNameValue }
    catch { return '' }
}

function Save-StoredCameraName([string]$name) {
    New-Item -Path $cameraRegKey -Force | Out-Null
    Set-ItemProperty -Path $cameraRegKey -Name $cameraNameValue -Value $name -Type String
}

function Remove-StoredCameraName {
    try { Remove-ItemProperty -Path $cameraRegKey -Name $cameraNameValue -ErrorAction Stop } catch { }
}

# Windows PowerShell 5.1 turns native stderr into a terminating error under 'Stop'; go through cmd.exe.
function Invoke-Tool([string]$exe, [string]$arguments) {
    $output = & cmd.exe /c "`"$exe`" $arguments 2>&1"
    return [pscustomobject]@{ ExitCode = $LASTEXITCODE; Output = ($output -join [Environment]::NewLine) }
}

# Model text that is safe inside a Windows camera name and as a cmd.exe argument.
function ConvertTo-CameraTag([string]$text) {
    if (-not $text) { return '' }
    $clean = ($text -replace '[^A-Za-z0-9 ._+()-]', ' ') -replace '\s+', ' '
    $clean = $clean.Trim()
    if ($clean.Length -gt 24) { $clean = $clean.Substring(0, 24).Trim() }
    return $clean
}

function Test-AdbServerListening {
    $client = New-Object System.Net.Sockets.TcpClient
    try {
        $pending = $client.BeginConnect('127.0.0.1', 5037, $null, $null)
        return ($pending.AsyncWaitHandle.WaitOne(500) -and $client.Connected)
    } catch { return $false } finally { $client.Close() }
}

# Model of the single authorized phone, if there is one. Returns '' when it cannot be read.
# Same adb selection rule as adb-forward-helper.ps1: if an adb server is already listening, use the adb.exe
# that started it (a client of another version would make adb restart that server); only when no server is
# running use the bundled adb in AdbDir (the installer's temporary copy) or adb on PATH, and stop that
# server afterwards if this function started it, so nothing keeps pointing at the temporary copy.
function Get-PhoneModel([string]$adbDir) {
    $adb = ''
    $serverRunning = Test-AdbServerListening
    if ($serverRunning) {
        $server = Get-CimInstance Win32_Process -Filter "Name='adb.exe'" -ErrorAction SilentlyContinue |
            Where-Object { $_.CommandLine -match 'fork-server|-L\s+tcp:5037|server' -and $_.ExecutablePath } |
            Select-Object -First 1
        if (-not $server) {
            Write-Log 'An adb server is running but its adb.exe could not be determined; keeping the default camera name.'
            return ''
        }
        $adb = $server.ExecutablePath
    } elseif ($adbDir -and (Test-Path -LiteralPath (Join-Path $adbDir 'adb.exe'))) {
        $adb = Join-Path $adbDir 'adb.exe'
    } else {
        $onPath = Get-Command adb.exe -ErrorAction SilentlyContinue
        if ($onPath) { $adb = $onPath.Source }
    }
    if (-not $adb) { return '' }
    try {
        $devices = @((Invoke-Tool $adb 'devices').Output -split "`r?`n" | Where-Object { $_ -match '^\S+\s+device$' })
        if ($devices.Count -ne 1) { return '' }
        $serial = ($devices[0] -split '\s+')[0]
        foreach ($prop in 'ro.product.marketname', 'ro.product.model') {
            $value = ((Invoke-Tool $adb "-s $serial shell getprop $prop").Output -split "`r?`n" | Select-Object -First 1)
            $tag = ConvertTo-CameraTag $value
            if ($tag) { return $tag }
        }
    } catch {
        Write-Log "Could not read the phone model ($($_.Exception.Message)); using the default camera name."
    } finally {
        # Only a server this probe started (none was listening before) is stopped here; a server that was
        # already running is never touched.
        if (-not $serverRunning -and $adb -and (Test-AdbServerListening)) {
            try { [void](Invoke-Tool $adb 'kill-server') } catch { }
        }
    }
    return ''
}

# Explicit -CameraName wins; otherwise "Webcam Android (model)" with one phone connected; otherwise the default.
function Resolve-CameraName {
    if ($CameraName) {
        $clean = ($CameraName -replace '[\x00-\x1F\x7F]', ' ') -replace '\s+', ' '
        $clean = $clean.Trim()
        if (-not $clean.StartsWith($cameraPrefix, [StringComparison]::Ordinal)) {
            throw "CameraName must start with '$cameraPrefix'."
        }
        if ($clean.Length -gt 48) { $clean = $clean.Substring(0, 48).Trim() }
        return $clean
    }
    $model = Get-PhoneModel $AdbDir
    if ($model) { return "$cameraPrefix ($model)" }
    return $cameraPrefix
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

# Copies a file, stopping the FrameServer service once if the destination is locked by it.
function Copy-ToInstall([string]$from, [string]$to) {
    if ((Test-Path -LiteralPath $to) -and ((Get-FileHash -LiteralPath $from).Hash -eq (Get-FileHash -LiteralPath $to).Hash)) {
        Write-Log "'$to' is already up to date."
        return
    }
    try {
        Copy-Item -LiteralPath $from -Destination $to -Force -ErrorAction Stop
    } catch [System.IO.IOException], [System.UnauthorizedAccessException] {
        Write-Log "'$to' is in use; stopping the FrameServer service (it restarts on demand)."
        Stop-FrameServer
        Copy-Item -LiteralPath $from -Destination $to -Force -ErrorAction Stop
    }
}

if (-not $DryRun -and -not (Test-Admin)) {
    $before = if (Test-Path $log) { @(Get-Content $log).Count } else { 0 }
    $elevateArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"",
                     '-SourceDir', "`"$SourceDir`"", '-InstallDir', "`"$InstallDir`"")
    if ($CameraName) { $elevateArgs += @('-CameraName', "`"$CameraName`"") }
    if ($AdbDir) { $elevateArgs += @('-AdbDir', "`"$AdbDir`"") }
    Write-Host 'Asking for elevation (one UAC prompt)...'
    $child = Start-Process powershell -Verb RunAs -Wait -PassThru -ArgumentList $elevateArgs
    if (Test-Path $log) { Get-Content $log | Select-Object -Skip $before | ForEach-Object { Write-Host $_ } }
    exit $child.ExitCode
}

$sourceDll = Join-Path $SourceDir $dllName
$sourceTool = Join-Path $SourceDir $toolName
$installedDll = Join-Path $InstallDir $dllName
$installedTool = Join-Path $InstallDir $toolName
$backup = "$installedDll.bak"
$hadDll = $false
$createdDir = $false
$resolvedCameraName = $cameraPrefix
$previousName = $cameraPrefix
$oldCameraRemoved = $false

try {
    $os = Get-CimInstance Win32_OperatingSystem
    if ([int]$os.BuildNumber -lt 22000) { throw "Windows 11 (build 22000 or later) is required; found build $($os.BuildNumber). On Windows 10 use install.ps1." }
    if ($os.OSArchitecture -notmatch '64') { throw 'x64 Windows is required.' }
    foreach ($file in $sourceDll, $sourceTool) {
        if (-not (Test-Path -LiteralPath $file)) { throw "Missing $file. Run build.cmd first, or pass -SourceDir." }
    }
    $profileRoot = Split-Path -Parent $env:USERPROFILE
    if ($InstallDir.StartsWith($profileRoot, [StringComparison]::OrdinalIgnoreCase)) {
        throw "InstallDir '$InstallDir' is inside a user profile folder, which the Frame Server service cannot read."
    }

    $hadDll = Test-Path -LiteralPath $installedDll
    $registered = Test-Path $clsidKey
    $present = Test-CameraPresent
    $resolvedCameraName = Resolve-CameraName
    $storedName = Get-StoredCameraName
    $previousName = if ($storedName) { $storedName } else { $cameraPrefix }
    $needsRename = $present -and ($previousName -ne $resolvedCameraName)
    Write-Log ("State: windows build {0}; installed DLL: {1}; CLSID registered: {2}; camera listed: {3}; camera name: '{4}'; previous name: '{5}'" -f `
        $os.BuildNumber, $hadDll, $registered, $present, $resolvedCameraName, $previousName)

    if ($DryRun) {
        Write-Host ''
        Write-Host 'Dry run: nothing was changed. A real run would:'
        Write-Host "  1. $(if ($hadDll) { 'back up and replace' } else { 'create the folder and copy' }) $dllName and $toolName in $InstallDir"
        if ($needsRename) {
            Write-Host "  2. remove the old camera '$previousName' (the name is part of the camera identity)"
            Write-Host "  3. run: $toolName install `"$installedDll`" `"$resolvedCameraName`"  (HKLM CLSID + system camera '$resolvedCameraName')"
            Write-Host "  4. check the camera shows up; on any failure, roll back and restore the old camera name"
        } else {
            Write-Host "  2. run: $toolName install `"$installedDll`" `"$resolvedCameraName`"  (HKLM CLSID + system camera '$resolvedCameraName')"
            Write-Host "  3. check the camera shows up; on any failure, roll back"
        }
        exit 0
    }

    Write-Log "--- installing from $SourceDir to $InstallDir"
    if (-not (Test-Path -LiteralPath $InstallDir)) {
        New-Item -ItemType Directory -Force $InstallDir | Out-Null
        $createdDir = $true
    }
    if ($hadDll) { Copy-Item -LiteralPath $installedDll -Destination $backup -Force }
    Copy-ToInstall $sourceDll $installedDll
    Copy-ToInstall $sourceTool $installedTool

    if ($needsRename) {
        Write-Log "--- removing the old camera '$previousName' before renaming to '$resolvedCameraName'"
        $removed = Invoke-Tool $installedTool "remove `"$previousName`""
        Write-Log $removed.Output
        # The camera can take a moment to disappear from the enumeration.
        $deadline = (Get-Date).AddSeconds(15)
        while ((Test-CameraPresent) -and (Get-Date) -lt $deadline) { Start-Sleep -Seconds 1 }
        if (Test-CameraPresent) { throw "Could not remove the old camera '$previousName' (exit $($removed.ExitCode)); it is still listed." }
        $oldCameraRemoved = $true
    }

    Write-Log "--- $toolName install `"$resolvedCameraName`""
    $result = Invoke-Tool $installedTool "install `"$installedDll`" `"$resolvedCameraName`""
    Write-Log $result.Output
    if ($result.ExitCode -ne 0) { throw "$toolName install failed with exit code $($result.ExitCode)." }
    Save-StoredCameraName $resolvedCameraName

    # The camera can take a moment to be enumerated after Start().
    $deadline = (Get-Date).AddSeconds(15)
    while (-not (Test-CameraPresent) -and (Get-Date) -lt $deadline) { Start-Sleep -Seconds 1 }
    if (-not (Test-CameraPresent)) { throw "'$resolvedCameraName' was created but Windows does not list it as a camera." }

    if (Test-Path -LiteralPath $backup) { Remove-Item -LiteralPath $backup -Force }
    Write-Log "Installed. '$resolvedCameraName' is available in camera apps. Run adb forward (connect-webcam.cmd) to see the phone."
    exit 0
} catch {
    Write-Log ('ERROR: ' + $_.Exception.Message)
    if ($DryRun) { exit 1 }
    Write-Log '--- rollback'
    try {
        if (-not $hadDll) {
            # Fresh install: undo the camera, the registration, the stored name and the files this run created.
            if (Test-Path -LiteralPath $installedTool) { [void](Invoke-Tool $installedTool "remove `"$resolvedCameraName`"") }
            if (Test-Path $clsidKey) { Remove-Item -Recurse -Force $clsidKey }
            Remove-StoredCameraName
            foreach ($file in $installedDll, $installedTool) {
                if (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file -Force -ErrorAction SilentlyContinue }
            }
            if ($createdDir -and -not (Get-ChildItem -LiteralPath $InstallDir -Force -ErrorAction SilentlyContinue)) {
                Remove-Item -LiteralPath $InstallDir -Force -ErrorAction SilentlyContinue
            }
        } elseif (Test-Path -LiteralPath $backup) {
            # Upgrade: put the previous DLL back. The registration is unchanged unless a rename had started.
            Copy-ToInstall $backup $installedDll
            Remove-Item -LiteralPath $backup -Force
            Write-Log 'Restored the previous DLL.'
            if ($oldCameraRemoved -and ($previousName -ne $resolvedCameraName)) {
                [void](Invoke-Tool $installedTool "remove `"$resolvedCameraName`"")
                $restore = Invoke-Tool $installedTool "install `"$installedDll`" `"$previousName`""
                Write-Log $restore.Output
                if ($restore.ExitCode -eq 0) {
                    Save-StoredCameraName $previousName
                    Write-Log "Restored the previous camera '$previousName'."
                } else {
                    Write-Log "Could not restore the previous camera '$previousName' (exit $($restore.ExitCode))."
                }
            }
        }
    } catch {
        Write-Log ('Rollback incomplete: ' + $_.Exception.Message)
    }
    exit 1
}
