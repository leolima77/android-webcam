@echo off
rem Re-creates "adb forward tcp:9000" so the "Webcam Android" camera shows the phone.
rem Runs once and exits: no background process, and it never restarts the adb server.
rem Usage: connect-webcam.cmd [serial] [silent]
rem   silent: do not wait for a key at the end (for scheduled tasks).
setlocal
set "SERIAL=%~1"
set "QUIET=%~2"
if /i "%SERIAL%"=="silent" (set "QUIET=silent" & set "SERIAL=")

set "ADB="
for /f "delims=" %%i in ('where adb 2^>nul') do if not defined ADB set "ADB=%%i"
if not defined ADB for /d %%d in ("%LOCALAPPDATA%\Microsoft\WinGet\Packages\Google.PlatformTools_*") do (
    if exist "%%d\platform-tools\adb.exe" set "ADB=%%d\platform-tools\adb.exe"
)
if not defined ADB (
    echo adb not found. Install it with: winget install Google.PlatformTools
    set "CODE=1"
    goto :done
)

set "STATE="
for /f "skip=1 tokens=1,2" %%a in ('"%ADB%" devices') do (
    if not defined STATE if not "%%b"=="" if not "%%a"=="*" (
        if "%SERIAL%"=="" (set "SERIAL=%%a" & set "STATE=%%b") else if /i "%SERIAL%"=="%%a" set "STATE=%%b"
    )
)

if not defined STATE (
    echo No phone found. Connect the USB cable and enable USB debugging.
    set "CODE=2"
    goto :done
)
if /i "%STATE%"=="unauthorized" (
    echo Phone %SERIAL% is not authorized. Unlock the screen and accept "Allow USB debugging".
    set "CODE=3"
    goto :done
)
if /i not "%STATE%"=="device" (
    echo Phone %SERIAL% is in state "%STATE%". Reconnect the cable.
    set "CODE=4"
    goto :done
)

"%ADB%" -s %SERIAL% forward tcp:9000 tcp:9000 >nul
if errorlevel 1 (
    echo Could not create the forward for %SERIAL%. Port 9000 may be in use.
    set "CODE=5"
    goto :done
)
echo Done: phone %SERIAL% forwarded on tcp:9000. Open the Webcam Android app on the phone.
set "CODE=0"

:done
if /i not "%QUIET%"=="silent" pause
exit /b %CODE%
