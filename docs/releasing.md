# Releasing the Windows 11 installer

A release is made by pushing a **semantic-version tag**. The workflow
`.github/workflows/windows-release.yml` builds the installer on a GitHub-hosted runner and publishes it as a GitHub
release. The EXE is never committed to git.

## How to release

1. Merge what you want to ship into `main`. A stable tag must point at a commit that is on `main`.
2. Tag and push (annotated tags are better, they record who and when):

   ```
   git tag -a v0.2.0 -m "Webcam Android 0.2.0"
   git push origin v0.2.0
   ```
3. Watch the run in the Actions tab. When it is green, the release has `WebcamAndroid-Setup-0.2.0.exe`,
   `SHA256SUMS.txt` and the notes from `windows-receiver/RELEASE_NOTES.md`.

Tag rules (checked by the workflow):
- `vMAJOR.MINOR.PATCH` or `vMAJOR.MINOR.PATCH-suffix` (for example `v0.2.0-rc.1`); no build metadata, no leading zeros,
  each number at most 65535 (it becomes the Windows file version).
- A tag **without** a suffix must be on `main`; a tag with a suffix may be cut from any branch (use it to test the
  pipeline or to share a build from a feature branch).
- Versions starting with `0.` and any suffixed version are published as **pre-releases**, so GitHub does not offer them
  as the "latest" release. Today everything is 0.x and unsigned.
- A release is never overwritten. To fix a bad release: delete the release and the tag, fix, and publish a **new** version.

To try the pipeline without releasing: push a branch (it builds and keeps the EXE as a workflow artifact for 14 days) or
use "Run workflow" (builds only). Both publish nothing.

## What the pipeline does

`build` job (read-only token): resolves the version from the tag; for a stable tag checks it is on `main`; installs
Inno Setup and fetches Android platform-tools, **each pinned by URL and SHA-256** (Inno Setup's Authenticode signature is
checked too); runs `installer/build-installer.ps1`, which builds with warnings as errors and re-checks every adb file
against its own pins and the Google signature on `adb.exe`; runs the camera-source self-test (informational); writes
`SHA256SUMS.txt`; uploads the artifact.

`release` job (only for tags; the only job with write access): checks the files against the checksums, creates a
**build-provenance attestation** for the EXE, refuses to overwrite an existing release, and creates the release with
`gh` (no third-party release action). The third-party-free design is deliberate: the actions used are GitHub's own and
are pinned by commit SHA.

Verify a download: `sha256sum -c SHA256SUMS.txt`, and `gh attestation verify WebcamAndroid-Setup-<version>.exe --repo leolima77/android-webcam`.

## What this pipeline does NOT guarantee (read before trusting a green run)

- **It does not prove the installer works.** The build, the pinned inputs and `/WX` warnings are checked. Installing the
  camera, the Frame Server, the phone path and the uninstall/rollback were tested by hand on one Windows 11 PC
  (`windows-receiver/ENGINEERING_NOTES.md`, section 7). A hosted runner is a Windows *Server* image with no phone and,
  possibly, no Media Foundation, so the self-test step is informational and an install smoke test is not attempted.
  Before publishing a release that changes the camera source, the decoder or the scripts, run the installer on a real
  Windows 11 machine.
- **The EXE is unsigned.** The attestation says *where* it was built (this repository's workflow), not *who* published it.
  Windows will still show an unknown-publisher / SmartScreen warning. When a certificate exists, add a signing step
  before `Checksums` (certificate in an encrypted secret, or a cloud signing service) and set `WEBCAM_SIGN_THUMBPRINT`;
  `build-installer.ps1` already has the hook, never exercised.
- **Nothing is stamped with the version except the installer.** `webcam-source.dll` and `virtual-camera.exe` carry no
  version resource, so a user cannot tell which release a DLL came from.
- **One tag = one product version, but only the Windows installer is built.** When the Android APK and the Mac receiver
  are published, decide whether they share the tag (one release, several assets) or have their own tags/prefixes
  (`windows-v1.2.0`). The workflow's tag pattern would then need a prefix.
- **The first run on GitHub is the real test of the workflow file.** It was written and reviewed offline and could not be
  linted here, so expect to fix a typo or a runner-image difference (Visual Studio / SDK version, `/WX` warnings from a
  newer compiler) on the first run.

## Repository settings worth enabling (not done by the workflow)

- A **tag ruleset** for `v*`: only maintainers can create or delete release tags, no force updates.
- **Immutable releases** (Settings, General): published releases and their assets cannot be altered afterwards.
- Branch protection on `main` (required review), so "stable tags are on main" means "reviewed".
- Workflow permissions default to read-only (the workflow already declares its own).

## Updating the pinned inputs

Inno Setup: change `INNO_URL` and `INNO_SHA256` in the workflow together. Platform-tools: change `PLATFORM_TOOLS_URL` and
`PLATFORM_TOOLS_SHA256`, and the four per-file hashes in `build-installer.ps1` and
`windows-receiver/installer/THIRD_PARTY_NOTICES.txt`. Download the new file into an empty folder, check Google's
signature on `adb.exe` and the hash, then update. Do not make the pins "latest": a release must be reproducible from the repo.
