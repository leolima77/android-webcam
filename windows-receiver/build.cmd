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
    /link mfplat.lib mfuuid.lib wmcodecdspuuid.lib ole32.lib ws2_32.lib user32.lib gdi32.lib d3d11.lib advapi32.lib || exit /b 1
cl /nologo /std:c++20 /utf-8 /EHsc /W4 /WX /O2 /DUNICODE /D_UNICODE ^
    /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_WIN32_WINNT=0x0A00 /Fobuild\ ^
    /LD source\camera_source.cpp receiver.cpp /Febuild\webcam-source.dll ^
    /link /DEF:source\camera_source.def mf.lib mfplat.lib mfuuid.lib mfsensorgroup.lib wmcodecdspuuid.lib ole32.lib ws2_32.lib d3d11.lib advapi32.lib || exit /b 1
cl /nologo /std:c++20 /utf-8 /EHsc /W4 /WX /O2 /DUNICODE /D_UNICODE ^
    /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_WIN32_WINNT=0x0A00 /Fobuild\ ^
    source\selftest.cpp /Febuild\source-selftest.exe ^
    /link mf.lib mfplat.lib mfuuid.lib ole32.lib || exit /b 1
cl /nologo /std:c++20 /utf-8 /EHsc /W4 /WX /O2 /DUNICODE /D_UNICODE ^
    /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_WIN32_WINNT=0x0A00 /Fobuild\ ^
    win11\virtual-camera.cpp /Febuild\virtual-camera.exe ^
    /link mfplat.lib mfuuid.lib ole32.lib advapi32.lib || exit /b 1
cl /nologo /std:c++20 /utf-8 /EHsc /W4 /WX /O2 /DUNICODE /D_UNICODE ^
    /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_WIN32_WINNT=0x0A00 /Fobuild\ ^
    tools\latency-probe.cpp receiver.cpp /Febuild\latency-probe.exe ^
    /link mfplat.lib mfuuid.lib wmcodecdspuuid.lib ole32.lib ws2_32.lib d3d11.lib advapi32.lib || exit /b 1
cl /nologo /std:c++20 /utf-8 /EHsc /W4 /WX /O2 /DUNICODE /D_UNICODE ^
    /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_WIN32_WINNT=0x0A00 /Fobuild\ ^
    tools\camera-client.cpp /Febuild\camera-client.exe ^
    /link mf.lib mfplat.lib mfreadwrite.lib mfuuid.lib ole32.lib || exit /b 1
cl /nologo /std:c++20 /utf-8 /EHsc /W4 /WX /O2 /DUNICODE /D_UNICODE ^
    /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_WIN32_WINNT=0x0A00 /Fobuild\ ^
    tools\chroma-check.cpp receiver.cpp /Febuild\chroma-check.exe ^
    /link mfplat.lib mfuuid.lib wmcodecdspuuid.lib ole32.lib ws2_32.lib d3d11.lib advapi32.lib || exit /b 1
cl /nologo /std:c++20 /utf-8 /EHsc /W4 /WX /O2 /DUNICODE /D_UNICODE ^
    /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_WIN32_WINNT=0x0A00 /Fobuild\ ^
    installer\helper-launcher.cpp /Febuild\adb-forward-launcher.exe ^
    /link /SUBSYSTEM:WINDOWS kernel32.lib || exit /b 1
exit /b %errorlevel%
