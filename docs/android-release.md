# Building the Android app and the signed release APK

Needs JDK 17 and the Android SDK (compileSdk 35); the repository's `local.properties` points at the SDK on the build machine.

## Debug build and unit tests

```sh
./gradlew testDebugUnitTest assembleDebug
adb install -r app/build/outputs/apk/debug/app-debug.apk
```

The unit tests cover the resolution preset selection (`ResolutionPresetsTest`): 16:9 is preferred over wider
modes, a 1080-high mode is never labelled 2K, and a 4:3 sensor still gets its 4K preset from the closest mode.
The emulator has no real H.264 camera; use a phone.

## Signed release APK

The release build reads its signing configuration from `keystore.properties` in the repository root, which is
git-ignored. The keystore itself lives outside the repository (for example `~/.android-webcam/webcam-release.p12`).
Never commit either file.

One-time setup, if the keystore does not exist yet:

```sh
mkdir -p ~/.android-webcam && chmod 700 ~/.android-webcam
keytool -genkeypair -storetype PKCS12 -keystore ~/.android-webcam/webcam-release.p12 \
  -alias webcam -keyalg RSA -keysize 4096 -validity 10000 \
  -dname "CN=Your Name, O=Webcam Android"
```

`keystore.properties` (repository root, `chmod 600`):

```properties
storeFile=/absolute/path/to/webcam-release.p12
storePassword=...
keyAlias=webcam
keyPassword=...
```

Build and check:

```sh
./gradlew assembleRelease
$ANDROID_HOME/build-tools/<version>/apksigner verify --print-certs app/build/outputs/apk/release/app-release.apk
```

Without `keystore.properties` the release build still works and produces an unsigned APK.

## CI release (GitHub Actions)

`.github/workflows/release.yml` builds the APK on every push/PR that touches the app and publishes it in the same
GitHub release as the Windows installer when a version tag `vX.Y.Z` is pushed. The tag stamps the version:
`-PappVersion=<tag without v> -PappVersionCode=major*10000+minor*100+patch`. The job decodes the keystore from the
`ANDROID_KEYSTORE_BASE64`, `ANDROID_KEYSTORE_PASSWORD`, `ANDROID_KEY_ALIAS` and `ANDROID_KEY_PASSWORD` secrets,
runs `testDebugUnitTest assembleRelease`, verifies the APK with `apksigner` and deletes the temporary signing files.
A tag without those secrets fails on purpose; a branch or fork PR builds a debug artifact instead (never published).
See `docs/releasing.md` for the commands that set the secrets.

## Installing and publishing

- **Sideloading:** `adb install -r app/build/outputs/apk/release/app-release.apk`. The release key differs from the
  debug key, so a phone with the debug app must uninstall it first (that clears the app's saved settings).
- **Google Play:** enroll in Play App Signing and keep this keystore as the **upload key**; losing it can be
  recovered through Play support, losing a self-managed signing key cannot. Play wants an Android App Bundle
  (`./gradlew bundleRelease`, output in `app/build/outputs/bundle/release/`); increment `versionCode` in
  `app/build.gradle.kts` for every upload.
- **GitHub Releases:** the APK is not attached to a release yet. Add it with the Windows installer when a release
  is cut, and list its SHA-256 next to the installer's.
- **Back up** the keystore and its passwords somewhere safe; without them existing installs cannot be updated.
