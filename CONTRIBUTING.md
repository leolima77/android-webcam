# Contributing

Thanks for helping. This file says how to propose a change so it can be reviewed quickly. Start with the
[README](README.md) for what the project is and where things live.

## Before you start

- **Open an issue first for anything large** (a new platform, a protocol change, Wi-Fi/pairing, a new installer step). Small
  fixes, docs and tests can go straight to a pull request.
- Check [windows-receiver/ENGINEERING_NOTES.md](windows-receiver/ENGINEERING_NOTES.md) if you touch the Windows camera. It
  records what crashed the Windows Frame Server and why; several "obvious" changes have already been tried and failed.
- **License:** the project is released under the MIT License (see `LICENSE`). Contribute only code you wrote or have the
  right to submit; by opening a pull request you agree that your contribution is licensed under the MIT License. Bundled
  third-party components (for example the Android platform-tools `adb`) keep their own licenses.

## Workflow

1. Fork, then branch from `main`: `feat/<short-name>` or `fix/<short-name>`.
2. Keep the change **small and single-purpose**. A refactor and a behaviour change are two pull requests.
3. Build and run the checks for the area you changed (table below) and **paste the real output in the pull request**.
4. Open the pull request against `main` and fill in the template.
5. Review comments are addressed with new commits; the maintainer merges (a merge commit, to keep history).

## Conventions

- **English everywhere:** code, comments, UI strings, documentation, commit messages, pull requests.
- **Commits:** a short imperative subject (about 70 characters), a blank line, then *why* the change is needed. Example:
  `Windows: skip the GPU decoder on non-Intel adapters`.
- **No binaries or secrets in git:** no `.exe`, `.dll`, `.apk`, certificates, keys, keystores, logs or traces. Releases are
  built by CI from a tag; `build/` and `dist/` are git-ignored.
- **Line endings:** the repository stores LF. On Windows `core.autocrlf=true` converts on checkout; do not mass-convert files.
- **Do not commit pictures from the camera** (they can contain faces or rooms). Delete frames saved by `camera-client --save`.
- Match the surrounding style; do not reformat code you are not changing.
- Update the documentation in the same pull request when behaviour, commands or limits change.

## What to run before you open a pull request

| You changed | Run | Expect |
|---|---|---|
| Windows C++ (`receiver.*`, `source/`, `win11/`, `tools/`) | `windows-receiver\build.cmd` | no errors (warnings are errors: `/W4 /WX`) |
| The camera source or decoder | `build\source-selftest.exe build\webcam-source.dll` | ends with `PASS` |
| The decoder or the GPU path | `build\chroma-check.exe` | `PASS` (it checks only your own GPU; say which one) |
| Latency, frame pacing, CPU | `build\latency-probe.exe`, `build\camera-client.exe 30` | include the numbers and the phone resolution |
| Install / uninstall scripts or the `.iss` | build the installer, then install, upgrade, uninstall (and a forced failure for rollback) **on a machine you can recover** | say exactly which of these you ran |
| Android app | `./gradlew assembleDebug`, then run it on a real phone | it builds and streams |
| macOS receiver | `swiftc -O main.swift -o webcam-receiver`, run against the phone | it shows the picture |
| Docs only | read it once as a newcomer | links and commands are correct |

CI (`.github/workflows/release.yml`) builds the Windows installer and the Android app (unit tests plus an APK) on
every pull request that touches `windows-receiver/`, `app/` or the Gradle build files. **It only proves the code
compiles and the pinned inputs match.** It does not install the camera, it has no phone, it does not run the Android
app, and it does not build the Mac receiver. Your manual test is the real check.

## Being honest about testing

The pull request asks for three lists: what you ran, what you did not run, and what could break. Use them. "Works on my
machine" with the phone model, Windows build and graphics card is useful; "should work" is not evidence. Please do not write
that something is validated unless you saw it work; mark it *measured*, *inferred* or *unknown*.

## Safe testing of system-level changes

Installing the camera registers a COM source in HKLM, copies a DLL under `C:\Program Files` and uses the Frame Server
service. A bad DLL can make the camera crash for every application. Use a spare PC or a VM where you can, keep the
uninstall path working, and never leave the trace marker (`C:\Users\Public\awebcam-trace.enable`) in place.

## Pinned inputs

The installer pins Android platform-tools and Inno Setup by SHA-256. To update one, change the URL and the hash together
after checking the new file; see [docs/releasing.md](docs/releasing.md). Do not switch a pin to "latest".

## Using an AI coding agent

Fine, and welcome. You remain responsible for the change. Point the agent at [AGENTS.md](AGENTS.md); review its diff before
opening the pull request, and make sure the testing section describes what was actually run, not what the agent expected.
