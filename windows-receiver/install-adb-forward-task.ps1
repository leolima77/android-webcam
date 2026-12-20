<#
.SYNOPSIS
  Re-creates "adb forward tcp:9000 tcp:9000" automatically after the phone's USB cable is reconnected.

.DESCRIPTION
  adb drops its port forwards when the phone is unplugged, and nothing restores them, so the
  "Webcam Android" camera falls back to the test pattern. This installs a per-user scheduled task:

    trigger : Kernel-PnP event 1010 (device removed) for this phone's USB instance id
    action  : adb -s <serial> wait-for-device forward tcp:9000 tcp:9000

  `adb wait-for-device` blocks without polling until the phone is back, then creates the forward and
  exits. Nothing stays resident: the task only runs after an unplug and is killed after
  -TimeLimitMinutes if the phone never returns.

  Needs NO administrator rights. It runs as the current user, only while that user is logged on.

  Limits: Windows logs the removal of a USB device but not its arrival (that log is off by default and
  enabling it needs admin), so this covers reconnects only. After a fresh boot or the first plug-in,
  run connect-webcam.cmd once. adb must keep the same serial; reinstall the task if you change phone.

.PARAMETER Serial
  adb serial of the phone (see `adb devices`). Default: the only authorized device that is connected.

.PARAMETER AdbPath
  Full path to adb.exe. Default: adb from PATH, then the winget platform-tools package.

.PARAMETER TimeLimitMinutes
  How long the task may wait for the phone to come back before it is stopped. Default: 10.

.PARAMETER TaskName
  Scheduled task name. Default: AndroidWebcam-AdbForward.

.EXAMPLE
  .\install-adb-forward-task.ps1
.EXAMPLE
  .\install-adb-forward-task.ps1 -Serial 59efd6f6 -TimeLimitMinutes 30
#>
[CmdletBinding()]
param(
    [string]$Serial,
    [string]$AdbPath,
    [ValidateRange(1, 1440)][int]$TimeLimitMinutes = 10,
    [string]$TaskName = 'AndroidWebcam-AdbForward'
)

$ErrorActionPreference = 'Stop'

function Find-Adb {
    $command = Get-Command adb.exe -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    $packages = Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages'
    $found = Get-ChildItem -Path (Join-Path $packages 'Google.PlatformTools*') -Recurse -Filter adb.exe -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($found) { return $found.FullName }
    throw 'adb.exe not found. Install it with: winget install Google.PlatformTools (or pass -AdbPath).'
}

function Get-AdbDevices([string]$adb) {
    # "adb devices" lines: "<serial>\t<state>"; the header and daemon messages have no tab.
    & $adb devices | ForEach-Object {
        $parts = $_ -split "`t"
        if ($parts.Count -eq 2) { [pscustomobject]@{ Serial = $parts[0].Trim(); State = $parts[1].Trim() } }
    }
}

if (-not $AdbPath) { $AdbPath = Find-Adb }
if (-not (Test-Path -LiteralPath $AdbPath)) { throw "adb not found at: $AdbPath" }
$AdbPath = (Resolve-Path -LiteralPath $AdbPath).Path

$devices = @(Get-AdbDevices $AdbPath)
if (-not $Serial) {
    $ready = @($devices | Where-Object State -eq 'device')
    if ($ready.Count -ne 1) {
        $listing = if ($devices) { ($devices | ForEach-Object { "$($_.Serial) ($($_.State))" }) -join ', ' } else { 'none' }
        throw "Expected exactly one authorized phone, found $($ready.Count) (devices: $listing). Connect and authorize the phone, or pass -Serial."
    }
    $Serial = $ready[0].Serial
}
$match = $devices | Where-Object { $_.Serial -eq $Serial }
if (-not $match) { throw "Serial '$Serial' is not connected right now. Connect the phone so its USB instance id can be read." }
if ($match.State -ne 'device') { throw "Phone '$Serial' is '$($match.State)'. Unlock it and accept the USB debugging prompt." }

# The removal event carries the USB instance id; the serial in it is written exactly as adb reports it,
# and the event filter compares case-sensitively, so only VID/PID come from PnP.
$pnp = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue |
    Where-Object { $_.InstanceId -like 'USB\VID_*' -and $_.InstanceId.EndsWith("\$Serial", [StringComparison]::OrdinalIgnoreCase) } |
    Select-Object -First 1
if (-not $pnp) { throw "No USB device with serial '$Serial' was found in Windows. Is it connected over USB (not Wi-Fi adb)?" }
$instanceId = ($pnp.InstanceId -replace '\\[^\\]+$', '') + '\' + $Serial

function ConvertTo-XmlText([string]$text) { [Security.SecurityElement]::Escape($text) }

$channel = 'Microsoft-Windows-Kernel-PnP/Device Management'
$query = "<QueryList><Query Id=`"0`" Path=`"$channel`"><Select Path=`"$channel`">" +
    "*[System[EventID=1010]] and *[EventData[Data[@Name='DeviceInstanceId']='$(ConvertTo-XmlText $instanceId)']]" +
    '</Select></Query></QueryList>'
$arguments = "-s $Serial wait-for-device forward tcp:9000 tcp:9000"

$taskXml = @"
<?xml version="1.0" encoding="UTF-16"?>
<Task version="1.2" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">
  <RegistrationInfo><Description>Re-creates adb forward tcp:9000 after the Android webcam phone is reconnected.</Description></RegistrationInfo>
  <Triggers>
    <EventTrigger>
      <Enabled>true</Enabled>
      <Subscription>$(ConvertTo-XmlText $query)</Subscription>
    </EventTrigger>
  </Triggers>
  <Principals>
    <Principal id="Author"><LogonType>InteractiveToken</LogonType><RunLevel>LeastPrivilege</RunLevel></Principal>
  </Principals>
  <Settings>
    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>
    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>
    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>
    <ExecutionTimeLimit>PT${TimeLimitMinutes}M</ExecutionTimeLimit>
    <Enabled>true</Enabled>
  </Settings>
  <Actions Context="Author">
    <Exec><Command>$(ConvertTo-XmlText $AdbPath)</Command><Arguments>$(ConvertTo-XmlText $arguments)</Arguments></Exec>
  </Actions>
</Task>
"@

$xmlFile = Join-Path $env:TEMP "$TaskName.xml"
try {
    [IO.File]::WriteAllText($xmlFile, $taskXml, [Text.Encoding]::Unicode)
    # Run through cmd.exe: under 'Stop', Windows PowerShell 5.1 turns native stderr into a terminating error.
    $output = & cmd.exe /c "schtasks.exe /Create /TN `"$TaskName`" /XML `"$xmlFile`" /F 2>&1"
    if ($LASTEXITCODE -ne 0) { throw "schtasks failed: $($output -join ' ')" }
} finally {
    Remove-Item -LiteralPath $xmlFile -ErrorAction SilentlyContinue
}

Write-Host "Installed scheduled task '$TaskName' (runs as $env:USERNAME, no admin needed)."
Write-Host "  phone   : $Serial  ($instanceId)"
Write-Host "  adb     : $AdbPath"
Write-Host "  trigger : this phone is unplugged; the task then waits up to $TimeLimitMinutes min for it to return"
Write-Host "  action  : adb $arguments"
Write-Host 'This does not cover the first connection after boot: run connect-webcam.cmd for that.'
Write-Host 'Remove it with: .\uninstall-adb-forward-task.ps1'
