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

### Installer EXE (the normal way to install)

Download it from the repository's **Releases** page (built and published by `.github/workflows/release.yml` when a version tag is pushed; see `docs/releasing.md`). The EXE is never committed to git.

`dist\WebcamAndroid-Setup-<version>.exe` installs everything with one UAC prompt: the camera "Webcam Android" (to `C:\Program Files\AndroidWebcam`), the unmodified Android platform-tools `adb` (Apache-2.0, see `installer\THIRD_PARTY_NOTICES.txt`) and a hidden helper that keeps `adb forward tcp:9000 tcp:9000` in place for you at every logon and every time the phone is plugged in. Nothing else is needed: no OBS, no compiler, no scripts to run. Uninstall it from "Installed apps" (or run `unins000.exe /VERYSILENT`); that removes the camera, the registration, the files and the helper.

**Camera name.** When exactly one authorized phone is connected during setup, `install-win11.ps1` reads its model with the bundled adb (`ro.product.marketname`, falling back to `ro.product.model`) and names the camera `Webcam Android (<model>)`; without a readable phone it stays "Webcam Android". The chosen name is stored in `HKLM\SOFTWARE\AndroidWebcam` (`CameraName`). Because Windows keys a virtual camera by its parameters, including the name, an upgrade that changes the name removes the old camera first (and restores it if the new install fails). Pass `-CameraName "Webcam Android (...)"` to `install-win11.ps1` to choose a name yourself; `virtual-camera.exe install <dll> [name]` and `remove [name]` accept the name directly. Windows appends "Windows Virtual Camera" to the name shown in apps.

Build it (needs Inno Setup 6 and the Windows SDK/MSVC): `powershell -File installer\build-installer.ps1`. It builds the binaries, checks adb against the pinned SHA-256 values, runs Inno Setup and prints the SHA-256 of the result. `dist\` is git-ignored: never commit binaries.

**What the EXE does not remove (v1):** the one-time USB debugging setup on the phone (see `installer\after-install.txt`, shown at the end of Setup); the maker's USB driver on some PCs (not bundled); the "unknown publisher" and SmartScreen warnings, because the EXE is **unsigned** (More info, then Run anyway); fixed 1280x720 at 30 fps output; USB only. Signing: set `WEBCAM_SIGN_THUMBPRINT` (and optionally `WEBCAM_SIGN_TIMESTAMP_URL`) before running `build-installer.ps1`; that path has never been run because no certificate exists yet.

How it works: Setup runs `install-win11.ps1` as a child process (`-ExecutionPolicy Bypass` for that process only; the machine policy is not changed). That script copies the DLL and `virtual-camera.exe`, registers the camera, checks Windows lists it and rolls back on failure; if it fails Setup stops before installing anything else. Uninstall runs `uninstall-win11.ps1` first and is cancelled, removing nothing, if that fails. The helper starts from `HKLM\...\Run` (all users, not elevated). The development scripts below remain as the fallback.

### From the scripts (development)

`install-win11.ps1` installs the camera and `uninstall-win11.ps1` removes it. Run them from a normal PowerShell prompt in this folder; each asks for elevation once (one UAC prompt) and logs to `%ProgramData%\AndroidWebcam\`:

```powershell
.\build.cmd
.\install-win11.ps1 -DryRun    # optional: show the current state and the plan, change nothing
.\install-win11.ps1            # copy to C:\Program Files\AndroidWebcam and create the camera
.\uninstall-win11.ps1          # remove the camera, the HKLM registration and the files
```

The installer copies `webcam-source.dll` and `virtual-camera.exe` to a folder the Frame Server (a service) can read, runs `virtual-camera.exe install` (it registers the source's CLSID in HKLM and creates a system-lifetime software camera with `MFCreateVirtualCamera`, with no driver package) and checks that Windows lists the camera. It is safe to repeat: an identical DLL is not copied again, a different one replaces the old DLL after a backup, and on failure it rolls back (it restores the previous DLL, or removes the camera, the registration and the files of a fresh install). If a camera app holds the DLL, it stops the `FrameServer` service, which restarts on demand, and retries; if it cannot, close Teams, the Camera app and browsers and run it again. Windows 10 uses `install.ps1`, which this does not touch.

Validated on Windows 11 25H2 (build 26200): the camera appears in the Camera app and shows the phone's video; without a phone it shows a test pattern. The two scripts were run for real on that machine: upgrade over an existing install, uninstall (camera gone, HKLM key gone, files gone, repeatable) and fresh install. The camera survives a reboot without reinstalling (the `adb forward` does not; see below). The Camera app was closed and reopened five times in a row with the Frame Server staying up. Not yet validated: Teams, Zoom and browsers, and the fresh-install rollback path (it only ran for the upgrade case, when the first attempt failed to stop the service and restored the DLL).

Notes from bringing it up, in case it regresses:

- `MFCreateVirtualCamera` is exported by `mfsensorgroup.dll`, not `mf.dll`.
- The Frame Server creates the registered CLSID as an `IMFActivate` and calls `ActivateObject` to get the media source; the stream must implement `IMFMediaStream2`.
- Samples must be stamped with the system clock (`MFGetSystemTime`) and carry `MFSampleExtension_DeviceTimestamp`. With relative timestamps starting at 0 the Frame Server discards every frame and, about 20 seconds after `Start`, the `FrameServer` service crashes (fail-fast `0xcfffffff`).
- When an app closes the camera, the Frame Server only sets the stream to `STOPPED`; when an app opens it again it calls `Start` on the same source. The source must answer that second `Start` with `MEUpdatedStream` and a new `MEStreamStarted`. Without them the Frame Server waits about 20 seconds and crashes itself (the same `0xcfffffff`). `source-selftest.exe` covers this case.

## Picture delay, CPU use and the phone's resolution

The phone sends H.264 at the resolution chosen in its settings, and the PC decodes all of it, although the system camera is always 1280×720. The software decoder cannot keep up with very large frames: at 2592×1952 it managed 16-21 fps (and fell to ~8 fps when the laptop got hot) while the phone sent 30, so the picture delay grew by about half a second per second, up to several seconds. Three things now prevent that:

- **GPU decoding** (D3D11/DXVA), used when it works and falling back to the software decoder when it does not. At 2400×1080 it takes 2-5% of a CPU core instead of 52-64%. To force a mode, set the environment variable `WEBCAM_DECODER` or, for the Frame Server service, the string value `Decoder` in `HKLM\SOFTWARE\AndroidWebcam` to `auto`, `software` or `hardware`. In `auto` mode the GPU is used only on **Intel** adapters (the only ones validated); on any other vendor the receiver uses software decoding. `hardware` forces the GPU on any adapter.
- **Bounded delay.** A separate thread reads the socket, so a slow decoder cannot back the TCP stream up. If more than 8 packets wait for the decoder, it skips ahead to the newest keyframe in the queue (the encoder sends one every second). The delay stays around a tenth of a second instead of growing; the cost is a visible jump when the PC really cannot keep up.
- **The phone is released when nothing uses the camera.** The Android app serves one client at a time and a new client replaces the old one, so the source holds the connection only while the Frame Server is requesting frames and lets go 8 seconds after the last request. That also lets the preview (`webcam-android.exe`) or a test tool use the phone while no app has the camera open.

- **Even frame pacing.** Frames are handed to the Frame Server from a high-resolution timer. With the default system timer (about 15.6 ms ticks) the gap between frames alternated between 32 and 47 ms; it is now 33.3 ms with a 99th percentile of 34 ms.

1080p or 720p on the phone is still the sensible choice: the output is 720p anyway and a lower resolution uses less battery, heat and USB bandwidth.

These numbers come from one laptop and one phone, and several are weaker than they look. `ENGINEERING_NOTES.md` has the measurements, the problems found, what is not proven and what to do next; read its section 4 before relying on any of this.

## Diagnosing the camera

The Frame Server runs the source inside a service, so there is no console. To log what it does, create the marker file (no administrator rights needed) and use the camera:

```powershell
New-Item C:\Users\Public\awebcam-trace.enable -ItemType File   # start logging
Get-Content C:\Users\Public\awebcam-trace.log -Tail 50          # read it
Remove-Item C:\Users\Public\awebcam-trace.enable                # stop logging
```

The log records the source's lifecycle (`Source.Start`, `Stream.start`, `Stream.restart`, `Stream.idle`, `Source.Shutdown`), the phone connection and the decoder in use, the `SetStreamState` calls and, every five seconds, `Stream.stats` (samples delivered, phone frames received, requests from the Frame Server). It rotates at 8 MB. To find a Frame Server crash, look for `Application Error` events for `svchost.exe_FrameServer` and read the last lines of the log before it.

`.\build\webcam-android.exe --probe 300` decodes 300 frames and reports the resolution and rate; use it with no app holding the camera.

`build.cmd` also builds two measurement tools (sources in `tools\`):

- `build\latency-probe.exe [frames] [--queue N] [--slow-ms N]` decodes the phone's stream with the same code as the camera and prints how far the picture falls behind real time and how much CPU it takes. It needs the phone to itself: close every app that uses the camera and wait about 10 seconds first.
- `build\camera-client.exe [seconds] [--save picture.bmp]` opens the "Webcam Android" camera like an app would and reports the delivery rate, the spacing between frames and the age of each sample; `--save` also writes the last frame as a BMP (it can contain the person in front of the camera, so delete it afterwards).
- `build\chroma-check.exe` encodes a picture of known colours, decodes it in software and on the GPU through the receiver and compares the two (exit code 0 = identical). It guards the GPU path against a wrong chroma-plane layout; it only checks the GPU of the machine it runs on.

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
- **`adb-forward-helper.ps1`**: a long-running per-user helper that covers the first connection after a reboot as well: it blocks in `adb wait-for-device`, creates the forward, blocks in `adb wait-for-disconnect`, and repeats. It uses the adb.exe of an adb server that is already running (never a different version, which would make adb restart that server) and only starts a server, with `-BundledAdb` or the adb on PATH, when none is running. It never runs `kill-server`. Log: `%LOCALAPPDATA%\AndroidWebcam\adb-forward.log`. The installer EXE installs it (hidden launcher at logon); from the scripts, run it with `powershell -File adb-forward-helper.ps1`.
- **`install-adb-forward-task.ps1`**: installs a per-user scheduled task that does this automatically after a reconnect. Windows logs the removal of a USB device but not its arrival (that log is off by default and enabling it needs admin), so the task triggers on the phone being **unplugged** and then runs `adb -s <serial> wait-for-device forward tcp:9000 tcp:9000`. That blocks without polling until the phone is back, creates the forward and exits, and it is killed after `-TimeLimitMinutes` (default 10) if the phone never returns. It does not cover the first connection after a reboot: use `connect-webcam.cmd` for that. Remove it with `uninstall-adb-forward-task.ps1`.

```powershell
.\install-adb-forward-task.ps1                 # phone must be connected and authorized
.\install-adb-forward-task.ps1 -Serial 59efd6f6 -TimeLimitMinutes 30
.\uninstall-adb-forward-task.ps1
```

Tested on one phone: after unplugging and replugging the cable, the forward was back the instant the device returned.
