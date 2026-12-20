@echo off
setlocal
pushd "%~dp0" || exit /b 1
call :build
set "BUILD_EXIT=%errorlevel%"
popd
exit /b %BUILD_EXIT%

:build
set "VS_PATH="

if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" (
    for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS_PATH=%%i"
    if not defined VS_PATH (
        echo MSVC x64 was not found. Use an x64 Developer Command Prompt.
        exit /b 1
    )
)
if defined VS_PATH call "%VS_PATH%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 || exit /b 1

if not exist build mkdir build || exit /b 1
cl /nologo /std:c++20 /utf-8 /EHsc /W4 /WX /O2 /DUNICODE /D_UNICODE ^
    /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_WIN32_WINNT=0x0A00 /Fobuild\ ^
    receiver.cpp preview.cpp /Febuild\webcam-android.exe ^
    /link mfplat.lib mfuuid.lib wmcodecdspuuid.lib ole32.lib ws2_32.lib user32.lib gdi32.lib
exit /b %errorlevel%
