# Webcam Android

Use an Android phone as a webcam for your computer, over a USB cable. On Windows 11 it appears as a normal camera
("Webcam Android") that Teams, Zoom, the Camera app and browsers can pick. No account, no cloud, no ads: the video goes
from the phone's camera to your PC through `adb` and never leaves the cable.

**Status: early preview.** It works end to end on the maintainer's setup (one phone, one Windows 11 PC) and is not yet
broadly tested. Read [Status](#status) before relying on it.

## Contents

- [Status](#status)
- [Install](#install) (Windows 11, Android app, macOS)
- [How it works](#how-it-works)
- [Repository map](#repository-map)
- [Develop: clone, build, test](#develop-clone-build-test)
- [Contribute](#contribute)
- [Security and privacy](#security-and-privacy) / [Privacy](#privacy) / [Code signing policy](#code-signing-policy) / [Known limitations](#known-limitations) / [License](#license)

## Status

| Part | State | Notes |
|---|---|---|
| Android app (`app/`) | Works on one phone (POCO F4). **Signed APK published from v0.2.0** (pre-release). | Rebuilt after the English translation and run on the phone: streams 1920×1080 at 30 fps by default. The release workflow builds and signs `WebcamAndroid-<version>.apk` on a version tag; the v0.1.0 release has no APK. Not on Google Play. Only the preset selection has unit tests. |
| Windows 11 camera + installer (`windows-receiver/`) | **Works.** Pre-release on [Releases](https://github.com/leolima77/android-webcam/releases). | One PC (Intel graphics), seen in the Windows Camera app. Teams, Zoom and browsers are untested. The installer is **unsigned**. |
| Windows 10 | **Not supported by the installer.** | A PnP driver path exists in the repo (`windows-receiver/install.ps1`) and an earlier session reported it working. It has not been re-verified and is not packaged. |
| macOS receiver (`mac-receiver/`) | A window that shows the phone's video; OBS can capture it. | **No native camera** (that needs a signed system extension). Build from source; there is no installer. |
| Wi-Fi mode | Exists in the app's settings. **Not validated, no authentication.** | USB is the supported path. |
| Linux | Not started. | |

## Install

### Windows 11 (build 22000 or later, 64-bit)

1. **Install the Android app** on the phone (see below).
2. **Download** `WebcamAndroid-Setup-<version>.exe` from the [Releases](https://github.com/leolima77/android-webcam/releases) page and run it. It asks for
   administrator permission once. Because the file is not code-signed yet, Windows shows "Windows protected your PC" or
   "unknown publisher": choose **More info**, then **Run anyway**. Edge may also block the download itself ("not commonly
   downloaded"): open the downloads list (Ctrl+J), click the three dots next to the file, choose **Keep**, then **Show more**
   and **Keep anyway**. (Optional check: the release lists the file's SHA-256
   and has a build-provenance attestation, `gh attestation verify <file> --repo leolima77/android-webcam`.)
3. **One-time phone setup:** turn on Developer options (Settings, About phone, tap "Build number" 7 times), then turn on
   **USB debugging**. Connect the cable and tap **Allow** on the phone's prompt.
4. Open the Webcam Android app on the phone. In any Windows app, choose the camera **Webcam Android** (named **Webcam Android (<phone model>)** when the phone was connected during setup and its model could be read).

The installer also sets up a small hidden helper that recreates the `adb` connection each time you sign in and each time
you plug the phone in. To uninstall: Windows Settings, Installed apps, Webcam Android.

If there is no picture: the phone must be unlocked with the app open and streaming; some phones need their maker's USB
driver before Windows can see them; only one receiver can connect to the phone at a time, so close other apps that hold the
camera; logs are in `%LOCALAPPDATA%\AndroidWebcam\adb-forward.log` and `%ProgramData%\AndroidWebcam\`.

What this version does not do: output is fixed at 1280x720, 30 fps; USB only; no installer signature.

### Android app

Download `WebcamAndroid-<version>.apk` from the [Releases](https://github.com/leolima77/android-webcam/releases) page and open it on the phone (or `adb install -r WebcamAndroid-<version>.apk`). The release workflow builds and signs the APK on every version tag (v0.2.0 is the first release that has one; the release notes show the signing certificate's SHA-256). To build it from source instead:

```sh
./gradlew testDebugUnitTest assembleDebug                 # needs JDK 17 and the Android SDK
adb install -r app/build/outputs/apk/debug/app-debug.apk  # a real phone: the emulator has no H.264 camera
```

For your own signed release APK (`./gradlew assembleRelease`) you need a keystore; see [docs/android-release.md](docs/android-release.md). The keystore and its passwords are never committed; CI reads them from repository secrets ([docs/releasing.md](docs/releasing.md)).

Android 8.0+ (API 26). The app asks for the camera permission (and notification permission on Android 13+) and shows a notification while streaming. Streaming starts by itself at the **1080p preset** (16:9 when the camera offers it, 1920×1080 on the POCO F4); the settings button (bottom right) changes camera, resolution (4K, 2K, 1080p, 720p, or the camera's maximum), fps, zoom, exposure, torch, stabilization and follow face. Close the app to stop.

### macOS

No installer. Build the receiver and run it with the phone connected:

```sh
cd mac-receiver && swiftc -O main.swift -o webcam-receiver
adb forward tcp:9000 tcp:9000
./webcam-receiver 127.0.0.1 9000     # shows the video in a window; capture it with OBS to use it in other apps
```

## How it works

```
 Android phone                                              Computer
 Camera2 -> MediaCodec (H.264) -> TCP :9000 --adb forward--> receiver -> decode -> a camera or a window
                                                              Windows 11: C++ / Media Foundation -> "Webcam Android"
                                                                          (Frame Server virtual camera, NV12 720p30)
                                                              macOS:      Swift / VideoToolbox   -> window
```

- The phone app runs a foreground service that encodes the camera with the hardware H.264 encoder and serves it on a TCP
  port. `adb forward tcp:9000 tcp:9000` makes that port reachable on the computer, over USB.
- **Protocol "WCM1".** Handshake: the 4 bytes `WCM1`. Then packets, big-endian:
  `[int32 length][uint8 flags][int64 ptsUs][H.264 Annex-B payload]`. `flags` bit0 = keyframe, bit1 = config (SPS/PPS). It is
  one-way and has no authentication. The phone accepts **one client at a time** (a new client replaces the old one) and
  drops to the next keyframe if the client falls behind; a keyframe is sent every second.
- **Windows 11.** A COM media source (`webcam-source.dll`) is registered as a system virtual camera with
  `MFCreateVirtualCamera`. The Windows *Frame Server* service loads it, so it runs without a console or UI in session 0.
  The receiver decodes on the GPU (Intel only for now) or in software, bounds the picture delay, and releases the phone
  when no app uses the camera.
  The hard-won details (what the Frame Server requires, what crashed it, measurements) are in
  [windows-receiver/ENGINEERING_NOTES.md](windows-receiver/ENGINEERING_NOTES.md). **Read that before changing the source.**

## Repository map

| Path | What it is |
|---|---|
| `app/src/main/java/dev/leonardo/webcam/` | Android app (Kotlin). `CameraEngine.kt` camera + encoder; `StreamService.kt` foreground service; `FrameServer.kt` WCM1 server; `Capabilities.kt`, `AppSettings.kt` what the device supports and the preferences; `MainActivity.kt`, `SettingsSheet.kt` UI |
| `mac-receiver/main.swift` | macOS receiver, a single file |
| `windows-receiver/receiver.cpp`, `receiver.hpp` | The WCM1 client and H.264 decoder (GPU or software), shared by the preview and the camera |
| `windows-receiver/source/` | The camera: `camera_source.cpp` (the Frame Server media source), `selftest.cpp` |
| `windows-receiver/win11/virtual-camera.cpp` | Tool that registers/removes the camera (`install` / `remove`) |
| `windows-receiver/preview.cpp` | Preview window (a way to test without the camera) |
| `windows-receiver/tools/` | `latency-probe`, `camera-client` (also saves a frame), `chroma-check` |
| `windows-receiver/install-win11.ps1`, `uninstall-win11.ps1` | The tested install/uninstall logic (backup, retries, rollback) |
| `windows-receiver/adb-forward-helper.ps1`, `connect-webcam.cmd` | Keeping `adb forward` alive |
| `windows-receiver/installer/` | Inno Setup script and `build-installer.ps1` that produce the EXE |
| `windows-receiver/install.ps1`, `uninstall.ps1` | Windows 10 PnP driver path (experimental) |
| `.github/workflows/release.yml` | CI: builds the Windows installer and the signed Android APK; publishes both from a version tag |
| `packaging/winget/` | winget manifest of a release (a copy for review; not published to winget yet). See its README |
| `docs/` | See below |

Documentation, and how far to trust each file:

| File | Use |
|---|---|
| [CONTRIBUTING.md](CONTRIBUTING.md) | How to propose a change |
| [AGENTS.md](AGENTS.md) | Rules and traps for AI coding agents (humans benefit too) |
| [windows-receiver/README.md](windows-receiver/README.md) | Windows build, install, diagnose, measurement tools |
| [windows-receiver/ENGINEERING_NOTES.md](windows-receiver/ENGINEERING_NOTES.md) | Problems found, measurements, what is **unproven**. The most honest document here |
| [docs/releasing.md](docs/releasing.md) | How a release is made (EXE and APK), Android signing secrets, what CI does not prove |
| [docs/android-release.md](docs/android-release.md) | Android build, keystore setup, signed release APK and Play notes |
| [docs/mac-session-pending.md](docs/mac-session-pending.md) | Work waiting for the Android/Mac toolchain |
| `docs/*-prompt.md` | Working briefs written for AI sessions (a delivery plan, a review of a reference project). Context, not documentation; parts are already done |
| `windows-receiver/PLAN.md` | Original Windows plan. Partly historical |

## Develop: clone, build, test

```sh
git clone https://github.com/leolima77/android-webcam.git
cd android-webcam
```

| To work on | You need | Build | Check |
|---|---|---|---|
| Android app | JDK 17, Android SDK (compileSdk 35), a real phone | `./gradlew assembleDebug` | install on the phone and stream |
| Windows camera / receiver | Windows 11, Visual Studio 2022 C++ tools (x64) and the Windows 11 SDK (22000 or later; developed on 26100) | `windows-receiver\build.cmd` (warnings are errors) | `build\source-selftest.exe build\webcam-source.dll` must print `PASS`; `build\chroma-check.exe` if you touch the decoder |
| Windows installer | the above, plus [Inno Setup 6](https://jrsoftware.org/isinfo.php), Android platform-tools 37.0.4 | `powershell -File windows-receiver\installer\build-installer.ps1` | install it on a machine you can recover (see below) |
| macOS receiver | macOS, Xcode command-line tools | `swiftc -O main.swift -o webcam-receiver` | run it against the phone |

Try the Windows receiver without installing anything: build, then `build\webcam-android.exe` (preview window, phone on
`adb forward tcp:9000 tcp:9000`). The camera itself is installed with `windows-receiver\install-win11.ps1` (asks for
elevation once) and removed with `uninstall-win11.ps1`.

Things worth knowing before you change code:

- **Installing a camera touches the system** (a service, HKLM, `C:\Program Files`). Test on a machine you can recover. A bug
  in the camera source can crash the Frame Server for every app on the PC.
- **The phone serves one client at a time.** A camera app, a browser tab or `latency-probe` can silently hold the slot and
  make a measurement meaningless. Close them and wait ~10 s.
- **Do not claim a validation you did not run.** Mark results measured, inferred or unknown. The notes in
  `ENGINEERING_NOTES.md` show why.
- There are **no automated tests for the Android app or the Mac receiver**, and CI builds only the Windows side.

| I want to... | Start at |
|---|---|
| change the picture quality, resolution or encoder | `Capabilities.kt`, `AppSettings.kt`, `CameraEngine.kt` |
| change the wire format | `FrameServer.kt`, `windows-receiver/receiver.cpp`, `mac-receiver/main.swift` (all three, and keep old clients working or bump the handshake) |
| fix a Windows camera behaviour | `windows-receiver/source/camera_source.cpp`, after reading `ENGINEERING_NOTES.md` |
| change decoding or latency | `windows-receiver/receiver.cpp`, then re-measure with `tools/latency-probe.cpp` |
| change install or uninstall | `install-win11.ps1`, `uninstall-win11.ps1`, `installer/WebcamAndroid.iss` |
| support another OS | add a receiver that speaks WCM1; see the Mac receiver for the smallest example |

## Contribute

Pull requests are welcome. Read [CONTRIBUTING.md](CONTRIBUTING.md) (conventions, what to run before you open one); the pull
request form asks for what you changed, how you tested it, and what you did not test. Everything in the repository (code,
comments, UI strings, docs, commit messages) is in English.

## Security and privacy

- The phone app uses the camera only (no microphone) and has no code that contacts a server (it only listens for the receiver).
- The stream is **not encrypted and has no authentication**. By default the app listens on the phone's loopback address, so
  only the `adb` connection over USB can reach it. The **Wi-Fi mode listens on all interfaces: anyone on the same network
  can view the camera.** Do not use it on a network you do not trust.
- The Windows installer asks for administrator rights because it registers a system camera and a service-loaded DLL. It
  bundles unmodified Android platform-tools (`adb`, Apache-2.0; see the installed `THIRD_PARTY_NOTICES.txt`) and never
  restarts or kills an `adb` server it did not start.
- Security problems: use the repository's private vulnerability reporting (Security tab) if it is enabled; otherwise open an issue that asks for a private channel and does not include details.

### Privacy

This project does not collect, store or send user data to any server, and it has no analytics or telemetry. The video goes
only from the phone to the receiver you connect: over the USB cable by default, or over your local network if you turn on
Wi-Fi mode. The phone app declares the `INTERNET` permission only because Android requires it to open that listening
socket; the repository has no HTTP client code. The Windows installer and helper do not download anything. Logs stay on your
computer (`%ProgramData%\AndroidWebcam\` and `%LOCALAPPDATA%\AndroidWebcam\`). The bundled Android platform-tools `adb` is
Google's unmodified program and keeps its own behaviour.

## Code signing policy

**The Windows installer is not code-signed yet**, which is why Windows SmartScreen warns when you download or run it (see
[Install](#install) for how to continue). The maintainer plans to apply for free code signing from the
[SignPath Foundation](https://signpath.org/) for open source projects. That application has not been made and nothing is
approved. Until then, check a download against the SHA-256 in the release notes and with the build-provenance attestation
(`gh attestation verify <file> --repo leolima77/android-webcam`).

If the application is accepted, this section will be updated with the signing statement that SignPath requires.

The project has a single maintainer, Leonardo Pereira ([leolima77](https://github.com/leolima77)), who holds the author,
reviewer and approver roles. Releases are built by GitHub Actions from a version tag (see [docs/releasing.md](docs/releasing.md)).

## Known limitations

- Windows output is fixed at 1280x720 at 30 fps (the phone can send more; it is scaled down).
- GPU decoding is used only on Intel graphics. On AMD and NVIDIA it falls back to software decoding (higher CPU at high
  phone resolutions); those GPUs are untested.
- The phone streams 1080p by default (1920×1080, 16:9 when the camera offers it). The 4K maximum (4000×2250 on the
  maintainer's phone) can be chosen in the settings; it is more than the 720p Windows output needs and costs CPU on
  machines without an Intel GPU.
- "Follow face" is a digital crop, not a moving camera; digital zoom is limited to 8x; the maximum resolution depends on the
  phone's encoder (H.264 level 5.2).
- If the phone goes to sleep the stream stops until the screen is woken.
- No native camera on macOS or Linux; no Windows 10 support in the installer.

## License

The project is released under the [MIT License](LICENSE). You may use, copy, modify and redistribute it, including
commercially, as long as the copyright notice and permission notice are kept. The unmodified Android platform-tools
bundled in the Windows installer (`adb`, see `THIRD_PARTY_NOTICES.txt`) remain under their own Apache-2.0 license and
are not covered by the MIT License.

By contributing you agree that your contribution is licensed under the MIT License.
