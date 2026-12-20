<#
.SYNOPSIS
  Keeps "adb forward tcp:9000 tcp:9000" in place for the phone, without ever restarting an adb server.

.DESCRIPTION
  Intended to run hidden, per user, from logon. Loop: wait for the phone (blocking, not polling), create
  the forward, then block until the phone disconnects, and start over. Safe by design:

  * It never runs "adb kill-server". An adb client of a different version than the running server makes the
    client restart that server (it would break Android Studio and friends), so the adb to use is chosen like this:
      1. an adb server is already listening on port 5037: use the SAME adb.exe that started it (found from the
         process); if that cannot be determined, do nothing and say so in the log;
      2. no server is running: use -BundledAdb if it exists, otherwise the first adb on PATH; this starts a server.
  * One device: used automatically. Several devices: pass -Serial (otherwise it logs a message and retries slowly).
  * "unauthorized" or no device: it waits and logs what the user has to do on the phone.
  * Only one copy runs per user (named mutex).

  Log: %LOCALAPPDATA%\AndroidWebcam\adb-forward.log (rotated at 256 KB).

.PARAMETER BundledAdb  adb.exe shipped with the installer, used only when no adb server is running.
.PARAMETER Serial      Target this phone when several devices are attached.
.PARAMETER Port        Forwarded TCP port (default 9000, the phone app's port).
.PARAMETER Once        Make the forward once and exit (for tests and for the installer).
#>
param(
    [string]$BundledAdb = '',
    [string]$Serial = '',
    [int]$Port = 9000,
    [switch]$Once
)

$ErrorActionPreference = 'Stop'
$logDir = Join-Path $env:LOCALAPPDATA 'AndroidWebcam'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null
$logFile = Join-Path $logDir 'adb-forward.log'

function Write-Log([string]$text) {
    try {
        if ((Test-Path $logFile) -and (Get-Item $logFile).Length -gt 256KB) {
            Move-Item -Force $logFile "$logFile.old"
        }
        Add-Content -Path $logFile -Value ("{0:yyyy-MM-dd HH:mm:ss} {1}" -f (Get-Date), $text)
    } catch { }
}

function Test-ServerListening {
    $client = New-Object System.Net.Sockets.TcpClient
    try {
        $pending = $client.BeginConnect('127.0.0.1', 5037, $null, $null)
        return ($pending.AsyncWaitHandle.WaitOne(500) -and $client.Connected)
    } catch { return $false } finally { $client.Close() }
}

# Returns the adb.exe to use, or $null (with the reason logged) when none is safe.
function Resolve-Adb {
    if (Test-ServerListening) {
        $servers = @(Get-CimInstance Win32_Process -Filter "Name='adb.exe'" |
            Where-Object { $_.CommandLine -match 'fork-server|-L\s+tcp:5037|server' -and $_.ExecutablePath })
        if ($servers.Count -ge 1) { return $servers[0].ExecutablePath }
        Write-Log 'An adb server is running but its adb.exe could not be determined; not touching it.'
        return $null
    }
    if ($BundledAdb -and (Test-Path $BundledAdb)) { return (Resolve-Path $BundledAdb).Path }
    $onPath = Get-Command adb.exe -ErrorAction SilentlyContinue
    if ($onPath) { return $onPath.Source }
    Write-Log 'No adb server is running and no adb.exe was found (bundled or on PATH).'
    return $null
}

# Parses "adb devices" into @{ serial; state } entries.
function Get-Devices([string]$adb) {
    $lines = & $adb devices 2>$null
    foreach ($line in $lines) {
        if ($line -match '^(\S+)\s+(device|unauthorized|offline|no permissions\S*)') {
            [pscustomobject]@{ Serial = $Matches[1]; State = $Matches[2] }
        }
    }
}

$mutex = New-Object System.Threading.Mutex($false, "Local\AndroidWebcamAdbForward")
if (-not $mutex.WaitOne(0)) { exit 0 }  # another copy is already running for this user

try {
    Write-Log "Helper started (port $Port, once=$($Once.IsPresent))."
    $lastMessage = ''
    $say = { param($m) if ($m -ne $script:lastMessage) { Write-Log $m; $script:lastMessage = $m } }
    while ($true) {
        $adb = Resolve-Adb
        if (-not $adb) {
            if ($Once) { exit 1 }
            Start-Sleep -Seconds 30
            continue
        }
        & $say "Using $adb"
        $devices = @(Get-Devices $adb)
        $target = $Serial
        if (-not $target) {
            $ready = @($devices | Where-Object State -eq 'device')
            if ($ready.Count -gt 1) {
                & $say 'Several devices are attached; pass -Serial <serial> to choose the phone.'
                if ($Once) { exit 1 }
                Start-Sleep -Seconds 30
                continue
            }
            if ($ready.Count -eq 1) { $target = $ready[0].Serial }
        }
        if (-not $target) {
            $unauthorized = @($devices | Where-Object State -eq 'unauthorized')
            if ($unauthorized.Count) {
                & $say 'The phone is connected but USB debugging is not authorised: unlock it and tap Allow on the RSA prompt.'
            } else {
                & $say 'Waiting for the phone (USB cable, USB debugging enabled).'
            }
        }
        # Blocks inside adb until the phone is ready; no polling.
        $waitArgs = if ($target) { @('-s', $target, 'wait-for-device') } else { @('wait-for-device') }
        & $adb @waitArgs 2>$null
        if ($LASTEXITCODE -ne 0) {
            & $say "wait-for-device failed (exit $LASTEXITCODE); retrying in 10 s."
            if ($Once) { exit 1 }
            Start-Sleep -Seconds 10
            continue
        }
        if (-not $target) {
            $ready = @(Get-Devices $adb | Where-Object State -eq 'device')
            if ($ready.Count -ne 1) { continue }  # several or none appeared: decide again from the top
            $target = $ready[0].Serial
        }
        $spec = "tcp:$Port"
        $existing = & $adb -s $target forward --list 2>$null
        if (-not ($existing | Where-Object { $_ -match "^\S+\s+$spec\s+$spec\s*$" })) {
            & $adb -s $target forward $spec $spec 2>&1 | Out-Null
            if ($LASTEXITCODE -ne 0) {
                & $say "forward failed (exit $LASTEXITCODE); retrying in 10 s."
                if ($Once) { exit 1 }
                Start-Sleep -Seconds 10
                continue
            }
            Write-Log "Forward $spec created for $target."
        } else {
            & $say "Forward $spec already present for $target."
        }
        if ($Once) { exit 0 }
        # Blocks until the phone goes away (or the server stops, which returns an error at once).
        & $adb -s $target wait-for-disconnect 2>$null
        Write-Log "Phone $target disconnected or the adb server stopped (exit $LASTEXITCODE); waiting again."
        $script:lastMessage = ''
        Start-Sleep -Seconds 2
    }
} finally {
    $mutex.ReleaseMutex()
    $mutex.Dispose()
}
