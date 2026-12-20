# Android app: status of the Mac-session items

These items needed the Android toolchain (JDK 17 + Android SDK), which the Windows 11 machine does not have.
They were done on the Mac on 2026-12-20 (branch `feat/android-release`). Remaining steps are listed at the end.

## Done

1. **Build after the English translation.** `./gradlew testDebugUnitTest assembleDebug` and `assembleRelease`
   succeed. Installed on the phone: UI in English, streaming starts by itself.
2. **Signed release APK.** `app/build.gradle.kts` reads `keystore.properties` from the repository root (git-ignored);
   without it the release build is unsigned. Keystore: `~/.android-webcam/webcam-release.p12` (alias `webcam`,
   RSA 4096, PKCS12). `apksigner verify` passes (APK Signature Scheme v2; certificate
   `CN=Leonardo Pereira, O=Webcam Android`). The release APK is not debug-enabled and was installed and run on the
   phone. Local copy: `dist/WebcamAndroid-1.0-release.apk` (not committed).
3. **16:9 presets.** `choosePresets` in `AppSettings.kt` now sorts candidates by closeness to 16:9 before area, so
   1920×1080 wins over 2400×1080 and 1280×720 over 1600×720 when both exist. The height band was also tightened to
   -10%/+5%, which fixes a latent bug: 1080-high modes could be labelled "2K" when the camera had no 1440 mode
   (the old 2K band started exactly at 1080). Unit tests: `app/src/test/java/dev/leonardo/webcam/ResolutionPresetsTest.kt`.
4. **Default resolution: 1080p.** `Settings` still stores `0×0` for "default"; `resolveStream` resolves it to the
   1080p preset (16:9 preferred) and falls back to the largest preset if the camera has no 1080p mode. The settings
   panel shows the 1080p chip selected from the start. On the POCO F4 the app now streams **1920×1080 at 30 fps**
   (12 Mbps) on a fresh install; the 4K maximum remains selectable. Existing installs keep their saved resolution.

5. **Settings UI pass (owner request).** Camera, resolution and fps are Material 3 exposed dropdown menus
   instead of chips; the restart footer note is gone; the live status overlay shows one line only (the detail
   line remains for error guidance). Exposure is shown in EV (`index × CONTROL_AE_COMPENSATION_STEP`, e.g.
   -0.5 EV instead of raw index -3) with a Reset action that returns to 0 EV; the button only appears when the
   value is not 0 EV. The slider itself is still linear in Camera2 index units over the camera's whole range
   (on the POCO F4, -24..+24 in 1/6 EV steps, i.e. ±4 EV), so 0 EV is the middle.

## Still open

- **Publish the APK:** the release workflow (`.github/workflows/release.yml`) now builds and signs the APK and
  attaches it to the GitHub release on a version tag, once the four `ANDROID_KEYSTORE_*` secrets are set and the
  branch is merged (`docs/releasing.md`). The v0.1.0 release predates it; a new tag (for example v0.2.0) is needed.
  Google Play is still open (Play App Signing, AAB via `./gradlew bundleRelease`; see `docs/android-release.md`).
- **Back up** the keystore and its passwords; losing them prevents updating sideloaded installs.
- **Not verified on the phone by the agent:** the settings panel contents after the change (the phone blocks ADB
  input on MIUI). The preset logic is unit-tested and the default stream was observed at 1920×1080.
- Camera switching resets the size to the default preset (1080p, or the largest when the camera has no 1080p
  mode) and saves it; this follows from the panel's `0×0` handling and was not re-checked on the phone.
