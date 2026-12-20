# Releasing Webcam Android (Windows installer and Android APK)

A release is made by pushing a **semantic-version tag**. The workflow `.github/workflows/release.yml` builds
the Windows installer and the Android APK on GitHub-hosted runners and publishes both as one GitHub release.
Neither the EXE nor the APK is ever committed to git.

## How to release

1. Merge what you want to ship into `main`. A stable tag must point at a commit that is on `main`.
2. Tag and push (annotated tags are better: they record who and when):

   ```
   git tag -a v0.2.0 -m "Webcam Android 0.2.0"
   git push origin v0.2.0
   ```

3. Watch the run in the Actions tab. When it is green, the release has:
   - `WebcamAndroid-Setup-0.2.0.exe` (Windows 11 installer, unsigned),
   - `WebcamAndroid-0.2.0.apk` (Android app, signed with the release key),
   - `SHA256SUMS.txt` (both files),
   - the notes from `windows-receiver/RELEASE_NOTES.md` plus the checksums and the APK signing certificate digest.

Tag rules (checked by the workflow):
- `vMAJOR.MINOR.PATCH` or `vMAJOR.MINOR.PATCH-suffix` (for example `v0.2.0-rc.1`); no build metadata, no leading zeros,
  each number at most 65535 (it becomes the Windows file version).
- A tag **without** a suffix must be on `main`; a tag with a suffix may be cut from any branch (use it to test the
  pipeline or to share a build from a feature branch).
- Versions starting with `0.` and any suffixed version are published as **pre-releases**, so GitHub does not offer them
  as the "latest" release. Today everything is 0.x and the Windows installer is unsigned.
- A release is never overwritten. To fix a bad release: delete the release and the tag, fix, and publish a **new** version.

The tag also stamps the Android app: `versionName` is the tag without `v` (for example `0.2.0`) and
`versionCode` is `major*10000 + minor*100 + patch` (`0.2.0` -> `200`). A pre-release shares the `versionCode` of
its core version; Play rejects a repeated `versionCode`, so do not upload both to Play. Local builds without the
Gradle properties use the defaults in `app/build.gradle.kts`.

To try the pipeline without releasing: push a branch (it builds and keeps the artifacts for 14 days) or use
"Run workflow" (builds only). Neither publishes anything.

## Android signing secrets (required for a tag)

The APK is signed inside the `android` job from four repository secrets (Settings, Secrets and variables, Actions).
Nothing is stored in the repository.

| Secret | Value |
|---|---|
| `ANDROID_KEYSTORE_BASE64` | Base64 of the PKCS12 keystore, on one line: `base64 -i ~/.android-webcam/webcam-release.p12 \| tr -d '\n'` |
| `ANDROID_KEYSTORE_PASSWORD` | Keystore password |
| `ANDROID_KEY_ALIAS` | `webcam` |
| `ANDROID_KEY_PASSWORD` | Key password |

With the GitHub CLI: `gh secret set ANDROID_KEYSTORE_PASSWORD` (prompts without echoing), and for the keystore
`base64 -i ~/.android-webcam/webcam-release.p12 | tr -d '\n' | gh secret set ANDROID_KEYSTORE_BASE64`. Check with
`gh secret list`.

- A **tag** without all four secrets fails before building: a release must not ship an unsigned or debug APK.
- A **branch or pull request** (including forks, which do not receive secrets) builds a debug APK artifact and logs a
  warning; nothing is published.
- The job decodes the keystore to `$RUNNER_TEMP`, writes the git-ignored `keystore.properties`, and deletes both in a
  step that runs even on failure. It never echoes the values.
- The release notes show the APK signing certificate SHA-256 (read by `apksigner` from the built APK), so a downloader
  can check that the APK was signed by the project key and not by a rebuilt copy.
- Anyone who can push workflows to the default branch and read secrets can change the pipeline; protect `main` and
  enable 2FA. Back up the keystore and its passwords outside GitHub: losing them prevents updating sideloaded installs.

## What the pipeline does

`windows` job (windows-2025, read-only token): resolves the version and the Android `versionCode` from the tag; for a
stable tag checks it is on `main`; installs Inno Setup and fetches Android platform-tools, **each pinned by URL and
SHA-256** (Inno Setup's Authenticode signature is checked too); runs `installer/build-installer.ps1`, which builds
with warnings as errors and re-checks every adb file against its own pins and the Google signature on `adb.exe`; runs
the camera-source self-test (informational); uploads the EXE.

`android` job (ubuntu-24.04, read-only token): uses Java 17 from the runner image; installs Android SDK platform 35
and build-tools 35.0.0 with `sdkmanager`; decodes the signing secrets; runs `testDebugUnitTest` and, when signed,
`assembleRelease` with `-PappVersion=<tag> -PappVersionCode=<code>`; verifies the APK with `apksigner` and uploads
`WebcamAndroid-<version>.apk`.

`release` job (only for tags; the only job with write access): downloads both artifacts, computes and verifies
`SHA256SUMS.txt` for both files, creates a **build-provenance attestation** for both, refuses to overwrite an existing
release, writes the notes and creates the release with `gh` (no third-party release action). The actions used are
GitHub's own and are pinned by commit SHA.

Verify a download: `sha256sum -c SHA256SUMS.txt`, and
`gh attestation verify WebcamAndroid-Setup-<version>.exe --repo leolima77/android-webcam` (or the `.apk`).

## What this pipeline does NOT guarantee (read before trusting a green run)

- **It does not prove either app works.** The builds, unit tests, pinned inputs and `/WX` warnings are checked.
  The Windows installer was tested by hand on one Windows 11 PC (`windows-receiver/ENGINEERING_NOTES.md`, section 7);
  the APK was installed and run on one phone (POCO F4). CI has no phone, no camera and no Windows 11 desktop, so it
  cannot install the camera, open the camera in an app or run the app.
- **The Android build runs on a different machine.** The runner's Java, Android SDK packages and network are pinned
  as far as possible, but the first run of the `android` job is its real test (expect a possible Gradle/SDK adjustment).
- **The EXE is unsigned.** The attestation says *where* it was built (this repository's workflow), not *who* published
  it. Windows will still show an unknown-publisher / SmartScreen warning. When a certificate exists, add a signing step
  before the release job (certificate in an encrypted secret, or a cloud signing service) and set `WEBCAM_SIGN_THUMBPRINT`;
  `build-installer.ps1` already has the hook, never exercised.
- **The APK is signed but not published on Google Play.** There is no AAB (`./gradlew bundleRelease`), no Play upload
  and no Play App Signing enrollment; the APK is distributed as a release asset.
- **The app and installer versions come from the same tag, but the Windows binaries carry no version resource**
  except the installer; `webcam-source.dll` and `virtual-camera.exe` cannot be told apart by release.
- **Only Windows 11 and Android are built.** The macOS receiver is still built from source.
- **The first run of this revision is the real test of the workflow file.** The Windows part already ran successfully
  for v0.1.0; the Android job and the combined release were added afterwards and could not be linted locally.

## Repository settings worth enabling (not done by the workflow)

- A **tag ruleset** for `v*`: only maintainers can create or delete release tags, no force updates.
- **Immutable releases** (Settings, General): published releases and their assets cannot be altered afterwards.
- Branch protection on `main` (required review), so "stable tags are on main" means "reviewed".
- Workflow permissions default to read-only (the workflow already declares its own).
- Secret scanning / push protection, and Actions allowed only from GitHub and the pinned actions.

## Updating the pinned inputs

Inno Setup and platform-tools: change the URL and SHA-256 together in the workflow and
`windows-receiver/installer/build-installer.ps1` / `THIRD_PARTY_NOTICES.txt` (see the comments there). Android SDK
packages are requested by exact version (`platforms;android-35`, `build-tools;35.0.0`) from Google's SDK repository.
Do not make the pins "latest": a release must be reproducible from the repo.
