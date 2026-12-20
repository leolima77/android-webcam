# Prompt to continue the Android webcam on Windows 11

You are continuing development of the virtual Android webcam on Windows 11 x64 (build 22000 or higher). Work on the `feat/windows-receiver` branch, in `windows-receiver/`. Read `windows-receiver/PLAN.md`, `windows-receiver/PROMPT_WINDOWS.md`, `windows-receiver/README.md` and this prompt. Do not change `app/` or `mac-receiver/`.

## What is already done (validated on Windows 10 22H2, build 19045)

- `source\camera_source.cpp`: COM source (`IMFMediaSourceEx`, `IMFMediaStream`, `IKsControl`, `IMFGetService`) that receives the phone's H.264 through the receiver (port 9000, via `adb forward`), converts it to 1280×720 NV12 with letterboxing and delivers 30 fps. Without a phone, it delivers a synthetic pattern. Builds into `build\webcam-source.dll` with `build.cmd`.
- `source\selftest.cpp`: loads the DLL in a local process without registering anything. Use `build\source-selftest.exe build\webcam-source.dll` to validate the source before any system registration.
- Windows 10: camera validated in the Frame Server and in the browser (webcamtests.com), with the phone connected.
- `win11\virtual-camera.cpp`: tool that registers the CLSID `{A3F1C2D4-7B6E-4F09-8C2A-51D9E4B7F063}` in HKLM, pointing to the DLL, and creates the camera with `MFCreateVirtualCamera` (software source, `MFVirtualCameraLifetime_System`, `MFVirtualCameraAccess_AllUsers`, name "Webcam Android"). `virtual-camera.exe remove` undoes the registration and the camera. It compiles with no errors or warnings, but **has not been run yet**.

## What is missing on Windows 11

1. **Prerequisites:** Visual Studio 2022 with MSVC x64 and Windows SDK 10.0.26100 (or the installed SDK). No WDK or driver is needed on Windows 11. Install the Android platform-tools if you will use the phone.
2. **Build:** run `.\build.cmd` in `windows-receiver`. Confirm that `build\webcam-source.dll` and `build\source-selftest.exe` were generated and that `build\source-selftest.exe build\webcam-source.dll` gives PASS.
3. **Compile the tool** (if `build\virtual-camera.exe` does not exist): from `windows-receiver\win11`, use `cl /nologo /std:c++20 /utf-8 /EHsc /W4 /WX /O2 /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_WIN32_WINNT=0x0A00 /Fo..\build\ virtual-camera.cpp /Fe..\build\virtual-camera.exe /link mfplat.lib mfuuid.lib ole32.lib advapi32.lib` inside the Developer Command Prompt.
4. **Stable DLL location:** copy `webcam-source.dll` to a path the Frame Server service can read, for example `C:\Program Files\AndroidWebcam\webcam-source.dll`. Do not use a user profile folder. The copy requires elevation.
5. **Install (elevated):** `build\virtual-camera.exe install "C:\Program Files\AndroidWebcam\webcam-source.dll"`. Confirm that the command ends with exit code 0 and the install message.
6. **Validate the camera:**
   - Open the Windows Camera app and check that "Webcam Android" shows up.
   - Open https://webcamtests.com/ and select the camera.
   - With the Webcam Android app open on the phone and `adb forward tcp:9000 tcp:9000` active, check that the phone's image shows up. Without a phone, the synthetic pattern should show up.
   - Check that Teams and Zoom, if installed, see the camera.
7. **Persistence:** restart Windows and check that the camera is still in the list without reinstalling. Record what happened.
8. **Removal:** `build\virtual-camera.exe remove` (elevated). Confirm that the camera disappears from the Camera app and that the key `HKLM\SOFTWARE\Classes\CLSID\{A3F1C2D4-7B6E-4F09-8C2A-51D9E4B7F063}` was deleted.
9. **Risks to check:**
   - `adb forward` disappears when the adb server restarts or the cable is reconnected. The source does not recreate the forwarding, so the camera falls back to the synthetic pattern until someone runs `adb forward` again. Note whether this recurs, and do not fix it without a decision.
   - The receiver uses port 9000 and Android accepts one TCP client at a time. Close the `webcam-android.exe` preview before testing the camera.
   - If `MFCreateVirtualCamera` fails with access denied, check `Settings > Privacy & security > Camera` and the elevation of the prompt. Preserve the exact error text.

## How to work

- Do not change the Windows 10 path (`install.ps1`, `uninstall.ps1`, the INF and the PnP package) without recording the change. It is validated and is what the user already uses.
- Ask for authorization before: installing or removing the camera, copying the DLL to `C:\Program Files`, changing HKLM, turning off or changing any system protection, or restarting the machine.
- Do not commit certificates, keys, binaries or logs. The `build\` folder is already ignored.
- At the end, report: files changed, the exact output of the build and test commands (copy, do not summarize), the result of each item on the validation list, and what was **not** validated.
- Commit or push only if the user asks.
