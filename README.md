# Webcam Android

Use an Android phone as a webcam for your computer, over a USB cable. On Windows 11 it appears as a normal camera
("Webcam Android") that camera apps can pick. No account, no cloud, no ads: by default the video goes from the phone's
camera to your PC through `adb` over the USB cable and nowhere else.

**Status: early preview.** Developed and tested on Windows 11 with a POCO F4 phone. Other phones and PCs may behave
differently; reports are welcome. See [Status](#status).

## Contents

- [Status](#status)
- [Install](#install) (Windows 11, Android app, macOS)
- [How it works](#how-it-works)
- [Repository map](#repository-map)
- [Develop: clone, build, test](#develop-clone-build-test)
- [Contribute](#contribute)
- [Security and privacy](#security-and-privacy) / [Privacy](#privacy) / [Code signing policy](#code-signing-policy) / [Good to know](#good-to-know) / [License](#license)

## Status

| Part | State | Notes |
|---|---|---|
| Android app (`app/`) | Signed APK on [Releases](https://github.com/leolima77/android-webcam/releases) (pre-release). | Streams 1920×1080 at 30 fps by default; up to the camera's maximum can be chosen. Developed on a POCO F4. |
| Windows 11 camera + installer (`windows-receiver/`) | Installer on [Releases](https://github.com/leolima77/android-webcam/releases) (pre-release). | Appears as the camera "Webcam Android" in the Windows Camera app, 1280x720 at 30 fps. Tested on Windows 11 with Intel graphics. |
| macOS receiver (`mac-receiver/`) | A window that shows the phone's video. | Build from source; capture the window with OBS to use it in other apps. |
| Wi-Fi mode | Optional, in the app's settings. | USB is the recommended path (see [Security and privacy](#security-and-privacy)). |
| Windows 10, Linux | Not available yet. | |

## Install

### Windows 11 (build 22000 or later, 64-bit)

1. **Install the Android app** on the phone (see [Android app](#android-app) below).
2. **Download** `WebcamAndroid-Setup-<version>.exe` from the [Releases](https://github.com/leolima77/android-webcam/releases) page.
3. **Check the file (recommended).** Compare its SHA-256 with `SHA256SUMS.txt` on the same release:
   `Get-FileHash .\WebcamAndroid-Setup-<version>.exe -Algorithm SHA256` (PowerShell). Releases also carry a build-provenance
   attestation: `gh attestation verify .\WebcamAndroid-Setup-<version>.exe --repo leolima77/android-webcam`.
4. **Run it.** Windows asks for administrator permission once, because Setup registers a system camera and installs a
   component that the Windows Frame Server loads.
5. **One-time phone setup:** turn on Developer options (Settings, About phone, tap "Build number" 7 times), then turn on
   **USB debugging**. Connect the cable and tap **Allow** on the phone's prompt.
6. Open the Webcam Android app on the phone. In any Windows app, choose the camera **Webcam Android** (named
   **Webcam Android (<phone model>)** when the phone was connected during setup and its model could be read).

**Windows security prompts.** The installer is not yet signed with a code-signing certificate (see
[Code signing policy](#code-signing-policy)), so Windows treats it as a new, unrecognised download. These prompts are
expected; continue only if you downloaded the file from this repository's Releases page and the SHA-256 matches:

- **Edge** may say the file "isn't commonly downloaded": open the downloads list (Ctrl+J), click the three dots next to
  the file, choose **Keep**, then **Show more** and **Keep anyway**.
- **Windows SmartScreen** may show "Windows protected your PC": choose **More info**, then **Run anyway**.
- **User Account Control** shows "unknown publisher": that is the same reason; choose **Yes** to continue.

The installer also sets up a small hidden helper that recreates the `adb` connection each time you sign in and each time
you plug the phone in. To uninstall: Windows Settings, Installed apps, Webcam Android. That removes the camera, its
registration, the files and the helper.

If there is no picture: the phone must be unlocked with the app open and streaming; some phones need their maker's USB
driver before Windows can see them; only one receiver can connect to the phone at a time, so close other apps that hold the
camera; logs are in `%LOCALAPPDATA%\AndroidWebcam\adb-forward.log` and `%ProgramData%\AndroidWebcam\`.

### Android app

Android 8.0 or later (API 26). The APK is signed with the project's release key and is not on Google Play yet, so Android
treats it as an app from an unknown source.

1. **Download** `WebcamAndroid-<version>.apk` from the [Releases](https://github.com/leolima77/android-webcam/releases)
   page, on the phone (or on the computer, then copy it to the phone).
2. **Check the file (recommended).** Compare its SHA-256 with `SHA256SUMS.txt` on the release. The release notes also list
   the SHA-256 of the signing certificate; with the Android SDK build-tools you can compare it:
   `apksigner verify --print-certs WebcamAndroid-<version>.apk`.
3. **Open the APK.** Android asks you to allow installs from the app you opened it with (your browser or file manager):
   turn it on for that app (Settings, Apps, Special access, Install unknown apps), then go back and install. You can turn
   it off again afterwards.
4. **Google Play Protect** may warn about an app from an unknown developer or offer to scan it. Choose **More details**,
   then **Install anyway**, or **Scan app** and then install. The wording and screens differ by Android version and phone
   maker.
5. Open **Webcam Android**, allow the camera (and notifications on Android 13+). It starts streaming by itself at the
   **1080p preset** (16:9 when the camera offers it, 1920×1080 on the POCO F4) and shows a notification while it runs.

A later APK from the same project installs over the previous one (it uses the same signing key). The settings button
(bottom right) changes camera, resolution (4K, 2K, 1080p, 720p, or the camera's maximum), fps, zoom, exposure, torch,
stabilization and follow face. Close the app to stop. Without a computer you can also install with
`adb install -r WebcamAndroid-<version>.apk`.

To build it from source instead (JDK 17 and the Android SDK):

```sh
./gradlew testDebugUnitTest assembleDebug
adb install -r app/build/outputs/apk/debug/app-debug.apk  # a real phone: the emulator has no H.264 camera
```

For your own signed release APK (`./gradlew assembleRelease`) you need a keystore; see
[docs/android-release.md](docs/android-release.md). The keystore and its passwords are never committed; CI reads them from
repository secrets ([docs/releasing.md](docs/releasing.md)).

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

Documentation:

| File | Use |
|---|---|
| [CONTRIBUTING.md](CONTRIBUTING.md) | How to propose a change |
| [AGENTS.md](AGENTS.md) | Rules and traps for AI coding agents (humans benefit too) |
| [windows-receiver/README.md](windows-receiver/README.md) | Windows build, install, diagnose, measurement tools |
| [windows-receiver/ENGINEERING_NOTES.md](windows-receiver/ENGINEERING_NOTES.md) | Design notes, measurements, what was tried and open questions |
| [docs/releasing.md](docs/releasing.md) | How a release is made (EXE and APK), Android signing secrets, what CI checks |
| [docs/android-release.md](docs/android-release.md) | Android build, keystore setup, signed release APK and Play notes |
| [docs/mac-session-pending.md](docs/mac-session-pending.md) | Notes for work done on the Mac (Android build, signing, macOS receiver) |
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
- **Say what you ran.** Mark results measured, inferred or unknown (see [CONTRIBUTING.md](CONTRIBUTING.md)).
- CI builds the Windows installer and the Android app (unit tests and a signed APK on a tag) on every pull request that
  touches them; the Mac receiver is built by hand.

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

- The phone app uses the camera only (no microphone) and has no code that contacts a server; it only listens for the receiver.
- The stream is not encrypted and has no authentication. By default the app listens on the phone's loopback address, so
  only the `adb` connection over USB can reach it. **Wi-Fi mode** makes it reachable from the local network, so turn it on
  only on a network you trust.
- The Windows installer asks for administrator rights because it registers a system camera and a component loaded by the
  Windows Frame Server. It bundles Google's unmodified Android platform-tools (`adb`, Apache-2.0; see the installed
  `THIRD_PARTY_NOTICES.txt`) and does not restart or stop an `adb` server it did not start.
- The APK and the installer are published with SHA-256 checksums (and a build-provenance attestation for the installer, a
  signing-certificate digest for the APK). See [Install](#install) to verify them.
- Security problems: use the repository's private vulnerability reporting (Security tab) if it is enabled; otherwise open an issue that asks for a private channel and does not include details.

### Privacy

This project does not collect, store or send user data to any server, and it has no analytics or telemetry. The video goes
only from the phone to the receiver you connect: over the USB cable by default, or over your local network if you turn on
Wi-Fi mode. The phone app declares the `INTERNET` permission only because Android requires it to open that listening
socket; the repository has no HTTP client code. The Windows installer and helper do not download anything. Logs stay on your
computer (`%ProgramData%\AndroidWebcam\` and `%LOCALAPPDATA%\AndroidWebcam\`). The bundled Android platform-tools `adb` is
Google's unmodified program and keeps its own behaviour.

## Code signing policy

The Windows installer is not yet signed with a code-signing certificate, which is why Windows SmartScreen shows a warning
for a new download (see [Install](#install)). The maintainer plans to apply for free code signing from the
[SignPath Foundation](https://signpath.org/) for open source projects; this section will carry the signing statement it
requires once that is in place. Until then, check a download with the SHA-256 in the release notes and the
build-provenance attestation (`gh attestation verify <file> --repo leolima77/android-webcam`).

The project has a single maintainer, Leonardo Pereira ([leolima77](https://github.com/leolima77)), who holds the author,
reviewer and approver roles. Releases are built by GitHub Actions from a version tag (see [docs/releasing.md](docs/releasing.md)).

## Good to know

- Windows output is 1280x720 at 30 fps (the phone can send more; it is scaled down).
- GPU decoding is used on Intel graphics; other GPUs use software decoding, which needs more CPU at high phone resolutions.
- The phone streams 1080p by default. The camera's maximum (4000×2250 on the maintainer's phone) can be chosen in the
  settings; it is more than the 720p Windows output needs.
- One receiver can use the phone at a time: close other apps that hold the camera before opening another.
- "Follow face" is a digital crop, not a moving camera; digital zoom goes up to 8x; the maximum resolution depends on the
  phone's encoder (H.264 level 5.2).
- If the phone goes to sleep the stream pauses until the screen is woken.
- macOS and Linux have no native camera yet, and the installer is for Windows 11 (no Windows 10 support).

## License

The project is released under the [MIT License](LICENSE). You may use, copy, modify and redistribute it, including
commercially, as long as the copyright notice and permission notice are kept. The unmodified Android platform-tools
bundled in the Windows installer (`adb`, see `THIRD_PARTY_NOTICES.txt`) remain under their own Apache-2.0 license and
are not covered by the MIT License.

By contributing you agree that your contribution is licensed under the MIT License.
