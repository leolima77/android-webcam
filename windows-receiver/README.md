# Android webcam on Windows

C++ receiver for Windows 10 22H2 x64 and Windows 11 x64. It shows the phone's video in a Win32 preview window and exposes it as a system camera ("Webcam Android"). Frames arrive over USB and are decoded by Media Foundation to NV12.

## Build and run the preview

Use MSVC x64 (Visual Studio 2022, "Desktop development with C++") with the Windows SDK. With the phone connected, USB debugging authorized and the Android app streaming, run this in the `windows-receiver` folder:

```powershell
.\build.cmd
adb devices
adb forward tcp:9000 tcp:9000
.\build\webcam-android.exe
```

`build.cmd` produces `webcam-android.exe` (preview), `webcam-source.dll` (the camera's COM media source), `source-selftest.exe` and `virtual-camera.exe` (Windows 11 registration tool) in `build\`.

The window title shows the visible resolution and the rate computed from the decoded frames' timestamps. The window tries to reconnect automatically when the stream stops. The Android app accepts one client at a time, so close the preview before running the probe or before opening the system camera.

## Test without a phone

Use Python 3 and an H.264 Annex-B file with access unit delimiters. FFmpeg can generate one:

```powershell
ffmpeg -f lavfi -i testsrc2=size=1280x720:rate=30 -t 3 -c:v libx264 -tune zerolatency -x264-params aud=1:repeat-headers=1 -pix_fmt yuv420p -f h264 sample.h264
python .\replay.py --clip 30 sample.h264
```

In another terminal, open the preview or run the windowless probe:

```powershell
.\build\webcam-android.exe --port 9001
.\build\webcam-android.exe --port 9001 --probe 60
```

Run one of the two lines at a time. To test a format change on the same connection, pass more than one `--clip FPS FILE` pair to the server.

Before registering anything with the system, check the camera source on its own:

```powershell
.\build\source-selftest.exe .\build\webcam-source.dll
```

It loads the DLL in-process, exercises both the media-source path and the `IMFActivate` path the Frame Server uses, and ends with `PASS`.

## Windows 11 (build 22000 or later): validated

`virtual-camera.exe` registers the source's CLSID in HKLM and creates a system-lifetime software camera with `MFCreateVirtualCamera`. It does not need a driver package. Run it from an elevated prompt, with the DLL in a location the Frame Server (a service) can read, such as `C:\Program Files\AndroidWebcam\`, not a user profile folder:

```powershell
# elevated
New-Item -ItemType Directory -Force 'C:\Program Files\AndroidWebcam'
Copy-Item .\build\webcam-source.dll 'C:\Program Files\AndroidWebcam\' -Force
.\build\virtual-camera.exe install 'C:\Program Files\AndroidWebcam\webcam-source.dll'
.\build\virtual-camera.exe remove      # undo the camera and the registration
```

To update an installed DLL, stop the `FrameServer` service first (it keeps the DLL loaded), copy, and let it start again on demand.

Validated on Windows 11 25H2 (build 26200): the camera appears in the Camera app and shows the phone's video; without a phone it shows a test pattern. Not yet validated: Teams, Zoom and browsers, surviving a reboot, and `remove`.

Notes from bringing it up, in case it regresses:

- `MFCreateVirtualCamera` is exported by `mfsensorgroup.dll`, not `mf.dll`.
- The Frame Server creates the registered CLSID as an `IMFActivate` and calls `ActivateObject` to get the media source; the stream must implement `IMFMediaStream2`.
- Samples must be stamped with the system clock (`MFGetSystemTime`) and carry `MFSampleExtension_DeviceTimestamp`. With relative timestamps starting at 0 the Frame Server discards every frame and, about 20 seconds after `Start`, the `FrameServer` service crashes (fail-fast `0xcfffffff`).
- Build with `/DWEBCAM_TRACE` to log every call the Frame Server makes into the source to `C:\Users\Public\awebcam-trace.log` (services can write there). It is off by default.

## Windows 10 22H2 (build 19045): driver status

- The COM source (`source\camera_source.cpp`) builds to `build\webcam-source.dll`. It receives the phone's H.264 through the preview receiver's code (port 9000, via `adb forward`) and publishes NV12 1280×720 at 30 fps. Without a phone it publishes a test pattern.
- The PnP package uses the INF in `build\driver`, with `AddService` for the UMDF reflector. It does not use `WUDFRD.inf`, which exists only on Windows 11.
- The catalog must be signed by a certificate the machine trusts. In a lab, use a test certificate and enable `testsigning` (requires a reboot). For distribution, signing still needs a decision (see PLAN.md).
- Install and uninstall, in PowerShell in the `windows-receiver` folder:

```powershell
.\install.ps1      # uses build\driver; asks for elevation once; rolls back on failure
.\uninstall.ps1    # removes the device node, the packages and the product CLSID
```

Logs are in `%ProgramData%\AndroidWebcam`.

## Keeping `adb forward` alive

`adb` drops `forward tcp:9000 tcp:9000` when the phone is unplugged (or the adb server restarts) and nothing restores it. Until it is recreated, the camera shows the test pattern instead of the phone. Two small tools, neither of which needs administrator rights and neither of which leaves a process running:

- **`connect-webcam.cmd`**: run it once after plugging the phone in. It finds `adb`, checks the phone is authorized and recreates the forward, with a clear message if not. It never restarts the adb server. Pass `[serial] [silent]` to target a phone or skip the final "press a key".
- **`install-adb-forward-task.ps1`**: installs a per-user scheduled task that does this automatically after a reconnect. Windows logs the removal of a USB device but not its arrival (that log is off by default and enabling it needs admin), so the task triggers on the phone being **unplugged** and then runs `adb -s <serial> wait-for-device forward tcp:9000 tcp:9000`. That blocks without polling until the phone is back, creates the forward and exits, and it is killed after `-TimeLimitMinutes` (default 10) if the phone never returns. It does not cover the first connection after a reboot: use `connect-webcam.cmd` for that. Remove it with `uninstall-adb-forward-task.ps1`.

```powershell
.\install-adb-forward-task.ps1                 # phone must be connected and authorized
.\install-adb-forward-task.ps1 -Serial 59efd6f6 -TimeLimitMinutes 30
.\uninstall-adb-forward-task.ps1
```

Tested on one phone: after unplugging and replugging the cable, the forward was back the instant the device returned.
