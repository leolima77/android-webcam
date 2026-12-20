# Handoff for Windows 10 and 11: Android webcam

Use this document inside `windows-receiver/`, on Windows. Also see the [integration plan](PLAN.md) for the validation criteria of each version.

---

## 1. Product goal

Turn an Android phone (Xiaomi, MIUI) into a computer webcam, in the style of Camo, DroidCam or XSplit Connect: the user installs it, connects it, and the camera shows up for browsers, Teams, Zoom and OBS, with no configuration beyond what is strictly necessary.

On Windows, the target is the **receiver + virtual camera** part. The phone already streams.

## 2. What already exists (do not rewrite)

### 2.1 Android app (`app/`, finished and working on the Xiaomi)
- Opening the app starts streaming automatically. There is no stop button. Closing the app ends the stream.
- Pipeline: Camera2 → MediaCodec H.264 (input surface) → TCP server.
- Server on `127.0.0.1:9000` (default "USB only" on). One client at a time.
- Encoder observed on the Xiaomi: `OMX.qcom.video.encoder.avc`. `KEY_COLOR_FORMAT = COLOR_FormatSurface` had to be set.
- Resolution: the app only offers sizes that H.264 level 5.2 accepts (≤ 36,864 macroblocks, ~9.4 Mpx). Above that, the encoder silently lowers the bitrate and the image gets blurry.
- Resolution presets in the panel: 4K, 2K, 1080p, 720p, chosen from what the camera offers. Fps: chips, with 30 as the default when available.
- Automatic bitrate: ~0.2 bit per pixel per frame (4K30 ≈ 50 Mbps), capped at the encoder maximum. There is no manual bitrate control anymore.
- Controls: zoom, exposure, torch, electronic stabilization and "follow face" (digital crop, minimum zoom of 1.5×). These take effect immediately.
- Changing camera, resolution, fps or the USB only option restarts the stream automatically. There is no "Apply" button.
- Interface: dark theme, status pill with a colored dot (green live, red on error, gray stopped), settings button in a side panel.
- App pending items: the panel may still show only 1080p and 720p for the front camera (it has no 4K or 2K). A 1080p preset showed up as 2400×1080, which is not 16:9. The README still describes the old UX.

### 2.2 Transport protocol (do not change the Android side)
- Handshake: the client receives the ASCII string `WCM1` (4 bytes) right on connection.
- Packet: `[int32 len][uint8 flags][int64 ptsUs][payload]`, all **big-endian**.
- `flags`: bit0 = keyframe; bit1 = config (SPS/PPS).
- Payload: H.264 in **Annex-B** (start codes `00 00 00 01`). The config packet arrives before the first keyframe.
- Slow client: the server drops the backlog and restarts at the next keyframe.
- Client behavior reference: `mac-receiver/main.swift`, which reads the protocol (~lines 240–260) and converts Annex-B → AVCC. Use it as a guide; do not copy the VideoToolbox part.

### 2.3 Mac receiver (`mac-receiver/main.swift`, works)
- Decodes with VideoToolbox and shows a window titled `Webcam Android · host:port · WxH · N fps`.
- The virtual camera on the Mac is currently **OBS Virtual Camera**, which captures that window. The native Mac extension is planned but not done.

### 2.4 USB transport
- The phone connects over USB. On the PC: `adb forward tcp:9000 tcp:9000`.
- This requires USB debugging on the phone. Wi-Fi pairing is not implemented yet (it is the next step on the Android side, together with the Mac version).

## 3. Environment context
- This Windows is a **Boot Camp** install on a MacBook (310 GB partition). macOS and Windows do not run at the same time.
- Do not commit without asking.
- There is no Xcode on the Mac, and no plan to install it. This does not affect Windows.
- The user has an Apple Developer account and a Google Play account. For Windows, the code-signing certificate decision **has not been made yet**. Do not assume one exists.

## 4. Decisions already made (do not reopen)
- **Initial x64 targets:** Windows 10 22H2 (build 19045) and Windows 11 (build 22000 or higher).
- **C++** for the COM and Media Foundation part. Do not use C# for the virtual camera.
- **Windows 11:** virtual camera via `MFCreateVirtualCamera`, with no project driver package.
- **Windows 10:** Camera Frame Server Custom Media Source, with our own UMDF stub and a PnP device. Both versions share the COM source. Do not implement a DirectShow filter.
- **No OBS** in the Windows path.
- Do not touch `app/` or `mac-receiver/`. Work only in `windows-receiver/`.

## 5. What needs to be done on Windows

### Phase 0: environment (start here)
- Confirm the Windows version, build and architecture. For Windows 10, validate on build 19045 x64 first.
- `adb version`: if it does not exist, install the Android platform-tools and add them to PATH.
- `adb devices`: the phone must show up as `device`. If it shows `unauthorized`, ask the user to accept USB debugging. If the list is empty, check the data cable, USB debugging and Windows enumeration before concluding that a driver is missing.
- Free space: `Get-PSDrive C | Select-Object Used,Free`.
- Build tools: confirm MSVC x64 and a Windows SDK compatible with the virtual camera API. For the UMDF stub, also check the WDK build that matches the SDK. **Ask for authorization before downloading large components.**
- With the Android app open and streaming, run `adb forward tcp:9000 tcp:9000` and confirm the `WCM1` handshake.
- **Stop here and report** the Windows version, the adb status and the free space.

### Phase 1: decoder receiver (no virtual camera)
- C++ program that connects to `127.0.0.1:9000`, reads the protocol from section 2.2, decodes H.264 with the Media Foundation decoder (`CLSID_CMSH264DecoderMFT`) and shows the video in a simple window.
- Window title: `Webcam Android · 127.0.0.1:9000 · WxH · N fps`, as on the Mac.
- Test without the phone first, if possible: a test server that sends an H.264 Annex-B file using the same protocol.
- Criterion: the window shows the phone's video with the correct resolution and fps.

### Phase 2: COM media source
- Common DLL that implements `IMFMediaSource`, `IMFMediaSourceEx`, `IMFMediaStream`, `IMFMediaEventGenerator` and `IKsControl`. Start with fixed-format NV12 and synthetic frames.
- Register the CLSID at machine scope using each version's mechanism, and confirm that the Frame Server can activate it as a service. Do the proof with synthetic frames on Windows 10 before integrating the source with the Android stream.

### Phase 3: virtual camera
- Windows 11: `MFCreateVirtualCamera(MFVirtualCameraType_SoftwareCameraSource, MFVirtualCameraLifetime_System, MFVirtualCameraAccess_AllUsers, "Webcam Android", "{CLSID}", ...)`.
- Windows 10: install the PnP device with the UMDF package and the INF that defines `CustomCaptureSourceClsid`. Validate the signature and the installation according to Phase 4.
- Confirm it shows up in Device Manager and in the Windows Camera app.
- Confirm it in the browser and in Teams/Zoom.
- If `E_ACCESSDENIED`: check `Settings > Privacy & security > Camera`. Tell me the exact error text.

### Phase 4: installer
- `install.ps1`: detects the target, registers the camera through the Windows 11 API or installs the Windows 10 PnP package, and checks adb. Asks for UAC once.
- Symmetric `uninstall.ps1`, with removal limited to the product's components.
- Do not sign anything without asking. On Windows 10, plan for HLK/WHCP certification to distribute the Frame Server package. Confirm the signing route before installing the prototype.

## 6. Working rules
- Do not run destructive commands (formatting, deleting partitions, changing boot, turning off system protection).
- Before installing large software (Build Tools, drivers), **ask**.
- Before changing the registry outside the virtual camera, **ask**.
- If you hit a permission, privacy or signing block, **stop** and show me the full error before working around it.
- Do not put tokens, passwords or personal data in project files.
- At the end of each phase, report: files changed, the exact output of the build and test commands (copy, do not summarize), and what was **not** validated.

## 7. Limits the user needs to know
- There is no pairing without USB debugging yet. For Windows, this means the user has to enable USB debugging on the phone.
- Installer signing and the signed catalog of the UMDF package are separate decisions. The Windows 10 package must meet the Windows driver signing requirements.
- Support for each version will be confirmed by the tests in the [integration plan](PLAN.md).

Start with **Phase 0** and stop to report.
