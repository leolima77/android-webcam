<#
.SYNOPSIS
  Removes the scheduled task created by install-adb-forward-task.ps1. Needs no administrator rights.

.PARAMETER TaskName
  Scheduled task name. Default: AndroidWebcam-AdbForward.
#>
[CmdletBinding()]
param(
    [string]$TaskName = 'AndroidWebcam-AdbForward'
)

$ErrorActionPreference = 'Stop'

# Windows PowerShell 5.1 turns anything a native command writes to stderr into a terminating error
# under 'Stop', so run schtasks through cmd.exe and judge it by its exit code only.
function Invoke-Schtasks([string]$arguments) {
    $output = & cmd.exe /c "schtasks.exe $arguments 2>&1"
    [pscustomobject]@{ ExitCode = $LASTEXITCODE; Output = ($output -join ' ') }
}

if ((Invoke-Schtasks "/Query /TN `"$TaskName`"").ExitCode -ne 0) {
    Write-Host "Scheduled task '$TaskName' is not installed. Nothing to do."
    exit 0
}

# Stop a pending "wait-for-device" first so no adb.exe is left waiting for the phone.
[void](Invoke-Schtasks "/End /TN `"$TaskName`"")

$deleted = Invoke-Schtasks "/Delete /TN `"$TaskName`" /F"
if ($deleted.ExitCode -ne 0) { throw "schtasks failed: $($deleted.Output)" }
Write-Host "Removed scheduled task '$TaskName'."
