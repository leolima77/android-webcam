# Webcam Android

Turns an Android phone into a webcam for your computer. Camera2 for capture, hardware H.264 (MediaCodec), streamed over TCP.

```
Android                                 Mac
Camera2 -> MediaCodec (H.264) -> TCP -> Swift receiver (VideoToolbox) -> window
                                                                      -> OBS Virtual Camera

Android                                 Windows 10 / 11
Camera2 -> MediaCodec (H.264) -> TCP -> C++ receiver (Media Foundation) -> preview window
                                                                         -> "Webcam Android" system camera
```

Status: prototype. On the Mac it works with OBS as a bridge to other apps. On Windows 11 it is a native system camera (validated in the Camera app); Windows 10 is validated too. See `windows-receiver/README.md` for details and limits.

## Layout

| File | Role |
|---|---|
| `app/.../CameraEngine.kt` | Camera2, H.264 encoder with an input surface, preview and "Follow face" |
| `app/.../StreamService.kt` | Foreground service: camera, encoder, server, wake lock and Wi-Fi lock |
| `app/.../FrameServer.kt` | WCM1 protocol, one client, backlog dropping with resume on a keyframe |
| `app/.../Capabilities.kt` | Queries what the camera and the encoder support |
| `app/.../AppSettings.kt` | Preferences, resolution presets (4K, 2K, 1080p, 720p) and automatic bitrate |
| `app/.../MainActivity.kt` | Main screen: preview, status and the settings panel |
| `app/.../SettingsSheet.kt` | Settings panel: camera, resolution, fps, zoom, exposure, torch, stabilization, "Follow face" and connection |
| `mac-receiver/main.swift` | macOS receiver: decodes and shows the video in a window |
| `windows-receiver/` | Windows receiver: preview window and the system camera (COM media source, Windows 11 virtual camera, Windows 10 PnP package) |

## Protocol

- Handshake: `WCM1`
- Packet: `[int32 len][uint8 flags][int64 ptsUs][payload Annex-B]`, big-endian
- `flags`: bit0 = keyframe, bit1 = config (SPS/PPS)

## Building the Android app

1. Requirements: Android 8.0+ (API 26), JDK 17 and the Android SDK.
2. Debug build:

   ```sh
   ./gradlew assembleDebug
   ```

3. Install on a physical device (the emulator has no real H.264 camera):

   ```sh
   adb install -r app/build/outputs/apk/debug/app-debug.apk
   ```

## Building the receiver (Mac)

```sh
cd mac-receiver
swiftc -O main.swift -o webcam-receiver
```

## Usage

1. On the phone, enable **USB debugging** and accept the computer's authorization.
2. Connect over USB and run this on the computer:

   ```sh
   adb forward tcp:9000 tcp:9000
   ./webcam-receiver 127.0.0.1 9000
   ```

3. Open the app on the phone. Streaming starts by itself, at the highest available resolution.
4. Settings: button in the bottom-right corner. Changing the camera, resolution, fps or the "USB only" option restarts the stream immediately. Zoom, exposure, torch and stabilization apply immediately.
5. To stop, close the app. There is no stop button.

## Known limitations

- **It does not show up as a native camera in Zoom, Meet or FaceTime on the Mac.** On the Mac, the bridge is OBS Virtual Camera capturing the receiver's window. A native virtual camera depends on a signed system extension.
- **USB connection only.** Wi-Fi mode exists in the settings, but it has not been validated end to end.
- **"Follow face" is a digital crop.** The camera does not move; the app shifts the crop inside the sensor and needs at least 1.5× zoom. It relies on the hardware's face detection.
- Digital zoom is limited to 8×.
- The maximum resolution depends on what the device's encoder accepts (H.264 level 5.2, ~9.4 Mpx). The preset list shows only what the camera really offers.
- If the phone goes to sleep, the stream stops until the screen is woken up.
