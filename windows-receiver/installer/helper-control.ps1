<#
.SYNOPSIS
  Stops the adb forward helper and the adb processes it owns, before an upgrade or uninstall.

.DESCRIPTION
  Used by the installer. It stops, for every user:
    * powershell.exe processes running adb-forward-helper.ps1;
    * the adb.exe children of those helpers that only wait (wait-for-device / wait-for-disconnect);
    * an adb server whose adb.exe lives in the install directory (started by the helper from the bundled
      adb because no other server was running). That server keeps adb.exe locked and is ours.
  It never touches an adb server whose adb.exe is anywhere else (Android Studio, platform-tools, winget...).
  It never runs "adb kill-server".

.PARAMETER InstallDir  The product's install folder.
#>
param([Parameter(Mandatory)][string]$InstallDir)

$ErrorActionPreference = 'Continue'
$installRoot = [IO.Path]::GetFullPath($InstallDir).TrimEnd('\') + '\'

function Stop-One([int]$processId, [string]$why) {
    try { Stop-Process -Id $processId -Force -ErrorAction Stop; Write-Host "Stopped $why (pid $processId)." }
    catch { Write-Host "Could not stop $why (pid $processId): $($_.Exception.Message)" }
}

$all = @(Get-CimInstance Win32_Process)
$helpers = @($all | Where-Object { $_.Name -eq 'powershell.exe' -and $_.CommandLine -match 'adb-forward-helper\.ps1' })
foreach ($helper in $helpers) {
    foreach ($child in @($all | Where-Object { $_.ParentProcessId -eq $helper.ProcessId -and $_.Name -eq 'adb.exe' -and $_.CommandLine -match 'wait-for-(device|disconnect)' })) {
        Stop-One $child.ProcessId 'adb wait child'
    }
    Stop-One $helper.ProcessId 'forward helper'
}
foreach ($server in @($all | Where-Object { $_.Name -eq 'adb.exe' -and $_.ExecutablePath -and
        $_.ExecutablePath.StartsWith($installRoot, [StringComparison]::OrdinalIgnoreCase) })) {
    Stop-One $server.ProcessId 'adb from the install folder'
}
exit 0
