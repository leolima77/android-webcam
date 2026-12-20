# Pending work for the Mac session (Android app)

Items that need the Android toolchain, which the Windows 11 machine does not have (no JDK, no Android SDK).
Nothing here is done yet. Each item says why it exists and how to know it is done.

## 1. Build and verify the Android app after the English translation

All comments and UI strings in `app/` were translated to English by a script-assisted pass. The code was
compared with the comments and strings stripped (no differing lines), but the app was **never built** after
the translation.
- Done when: `./gradlew assembleDebug` succeeds and the app runs on the phone with the English UI.
- Unknown: whether the Mac has Android Studio or a JDK (it has no Xcode). If it has neither, this item
  blocks the signed APK below.

## 2. Signed release APK

Needed so a user can install the phone app without developer tooling. The owner has a Google Play account.
- Decide with the owner: Play Store release or a signed APK for sideloading.
- Do not commit keystores or passwords.

## 3. 16:9 preset fix

`resolutionPresets` in `AppSettings.kt` accepts any size whose height falls in a tolerance range and picks
the largest, preferring 16:9 only as a tie-breaker. The Windows receiver output is fixed 16:9, so a
non-16:9 preset is letterboxed. Make the presets 16:9 where the camera offers it.

## 4. Default resolution: consider 1080p instead of "maximum"

Today the default is `width = 0`, `height = 0`, meaning the largest resolution the encoder accepts
(4000x2250 on the POCO F4, automatic bitrate about 50 Mbps at 30 fps).
- Why change it: the Windows receiver decodes on the GPU only on Intel adapters (the only validated
  vendor). On AMD/NVIDIA it uses software decoding, which cost about 150% of a CPU core at 4000x2250
  (measured on an Intel machine forced to software). The bounded queue keeps the delay low, but the frame
  rate can drop. The Windows camera output is 1280x720, so a 4K stream is mostly wasted work.
- Trade-off: a 1080p default gives a lower-quality picture for users who zoom or crop, and changes the
  behaviour existing users see. This is the owner's decision; do not change it without asking.
- Done when: the owner chose the default, the change is made in `AppSettings.kt` (`Settings` defaults and
  `resolveStream` fallback), and a fresh install streams at that size.
- Test: reinstall (or clear app data) so the saved settings do not hide the default.

## Related

- `docs/windows11-delivery-prompt.md` (items 5 and 6 refer to this file).
- `windows-receiver/ENGINEERING_NOTES.md` for the decode measurements.
