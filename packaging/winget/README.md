# winget manifest

`manifests/l/leolima77/WebcamAndroid/<version>/` is the [winget](https://learn.microsoft.com/windows/package-manager/)
manifest of a release: a version file, an installer file and a locale file (schema 1.6.0). It points at the installer
attached to the GitHub release and pins its SHA-256, so winget refuses a file that differs.

**This folder is a copy for review. Nothing here is published.** `winget install` reads the community repository
[microsoft/winget-pkgs](https://github.com/microsoft/winget-pkgs); the manifest only becomes installable after a pull request
there is merged (it is validated by Microsoft's pipeline, which scans the installer).

## What was checked

- `winget validate --manifest <folder>`: passes (schema and required fields only).
- The SHA-256 equals the one in the release's `SHA256SUMS.txt` and the hash of the downloaded installer.
- **Not checked:** an actual `winget install` from this manifest (it needs the `LocalManifestFiles` setting, an
  administrator change), the silent install through winget, and acceptance by the winget-pkgs validation. The installer is
  unsigned and the version is a pre-release; either can make that validation stricter or slower.

## Update for a new release

1. Copy the newest version folder to `<new version>`.
2. In the three files change `PackageVersion`, `ReleaseDate` and the URLs.
3. Put the new installer's SHA-256 (from the release's `SHA256SUMS.txt`) in `InstallerSha256`.
4. Run `winget validate --manifest <folder>`.
5. Submit with `wingetcreate update leolima77.WebcamAndroid --version <new> --urls <installer url> --submit`
   (or open a pull request to microsoft/winget-pkgs with the three files under
   `manifests/l/leolima77/WebcamAndroid/<version>/`).

`ProductCode` is the installer's AppId (`{B7D0E5A2-3C4F-4E8B-9A61-2F5D8C1E7A94}`, never changes) plus `_is1`, which is the
Inno Setup uninstall key; winget uses it to detect an installed copy and to upgrade.
