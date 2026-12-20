# Webcam Android for Windows 11, version {{VERSION}} (preview)

Use your Android phone as a camera in Teams, Zoom, the Windows Camera app and browsers.

## Install

1. Run `WebcamAndroid-Setup-{{VERSION}}.exe` and accept the one administrator (UAC) prompt.
   The EXE is **not signed**, so Windows shows "Windows protected your PC" / "unknown publisher":
   choose **More info**, then **Run anyway**.
2. On the phone: install and open the Webcam Android app. One time only, enable Developer options and
   **USB debugging**, connect the USB cable and tap **Allow** on the phone's prompt.
3. In any app, choose the camera **Webcam Android**.

To uninstall: Windows Settings, Installed apps, Webcam Android.

## What it needs

Windows 11 (build 22000 or later), 64-bit. A USB cable. Some phones need their maker's USB driver
before Windows can reach them (not included).

## Limits of this version

- The camera output is fixed at 1280x720, 30 fps. USB only (no Wi-Fi).
- The phone serves one program at a time: close other apps that hold the camera.
- GPU decoding is used only on Intel graphics. On AMD and NVIDIA the picture is decoded in software
  (more CPU at high phone resolutions). AMD and NVIDIA have not been tested.
- Validated on one PC and one phone (Intel graphics, POCO F4). Not validated on other PCs, in Teams, Zoom or
  browsers, after a reboot of the installed EXE, or with Windows 10 (not supported by this installer).
- Unsigned installer (see above).

## Included third-party software

Android platform-tools `adb` 37.0.4 (Apache-2.0), unmodified; see `THIRD_PARTY_NOTICES.txt` in the
install folder.

## For developers

`powershell -File windows-receiver\installer\build-installer.ps1` builds the installer (needs Inno Setup 6).
Details, tests and open items: `windows-receiver/ENGINEERING_NOTES.md` section 7.
