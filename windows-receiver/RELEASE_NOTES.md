# Webcam Android for Windows 11 and Android, version {{VERSION}} (preview)

Use your Android phone as a USB webcam on Windows 11, and install the matching Android app.

This release has two downloads:

- `WebcamAndroid-Setup-{{VERSION}}.exe` - the Windows 11 installer (camera "Webcam Android", or
  "Webcam Android (<phone model>)" when the phone was connected during setup).
- `WebcamAndroid-{{VERSION}}.apk` - the Android app, signed with the project's release key.

## Windows 11 (build 22000 or later, 64-bit)

1. Run `WebcamAndroid-Setup-{{VERSION}}.exe` and accept the one administrator (UAC) prompt.
   The EXE is **not signed**, so Windows shows "Windows protected your PC" / "unknown publisher":
   choose **More info**, then **Run anyway**.
2. On the phone: install and open the Android app (below). One time only, enable Developer options and
   **USB debugging**, connect the USB cable and tap **Allow** on the phone's prompt.
3. In any app, choose the camera **Webcam Android** (or **Webcam Android (<phone model>)** when the
   phone was connected during setup; Windows appends "Windows Virtual Camera" to the name it shows).

To uninstall: Windows Settings, Installed apps, Webcam Android.

## Android app (8.0 or later)

1. Copy `WebcamAndroid-{{VERSION}}.apk` to the phone and open it (allow "install unknown apps" for the file
   manager when asked), or run `adb install -r WebcamAndroid-{{VERSION}}.apk`. A phone with an earlier
   debug build must uninstall it first (different signing key; that clears the app's saved settings).
2. Open the app: streaming starts by itself. It asks for camera permission (and notification permission on
   Android 13+). Close the app to stop.
3. The settings button (bottom right) changes camera, resolution (4K, 2K, 1080p, 720p; 1080p is the default,
   16:9 when the camera offers it), fps, zoom, exposure (in EV, with Reset), torch, stabilization, follow face
   and USB-only mode. Changes to camera, resolution, fps or connection restart the stream immediately.

## What it needs

- Windows 11 (build 22000 or later), 64-bit, for the installer. The Android app alone needs Android 8.0+.
- A USB cable. Some phones need their maker's USB driver before Windows can reach them (not included).
- A one-time phone setting: USB debugging enabled and authorized.

## Limits of this version

- The Windows camera output is fixed at 1280x720, 30 fps. USB only (no Wi-Fi).
- The phone serves one program at a time: close other apps that hold the camera.
- GPU decoding on Windows is used only on Intel graphics. On AMD and NVIDIA the picture is decoded in
  software (more CPU at high phone resolutions). AMD and NVIDIA have not been tested.
- Windows: validated on one PC and one phone (Intel graphics, POCO F4). Not validated in Teams, Zoom or
  browsers, after a reboot of the installed EXE, or with Windows 10 (not supported by this installer).
- Android: validated on one phone (POCO F4). Preset selection has unit tests; the rest has none.
- Unsigned Windows installer (see above). The APK is signed, but not published on Google Play.

## Included third-party software

Android platform-tools `adb` 37.0.4 (Apache-2.0), unmodified; see `THIRD_PARTY_NOTICES.txt` in the
Windows install folder.

## For developers

- Windows: `powershell -File windows-receiver\installer\build-installer.ps1` (needs Inno Setup 6).
- Android: `./gradlew testDebugUnitTest assembleRelease` (see `docs/android-release.md` for the keystore).
- Details, tests and open items: `windows-receiver/ENGINEERING_NOTES.md`, `docs/releasing.md`.
