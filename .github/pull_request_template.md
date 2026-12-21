<!-- Thanks for the pull request. Fill in every section; delete a line only if it truly does not apply.
     Everything in the repository, including this text, is in English. See CONTRIBUTING.md. -->

## What and why

<!-- One or two sentences: what changes, and the problem it solves. Link the issue: "Fixes #123". -->

## Area

- [ ] Android app (`app/`)
- [ ] Windows camera / receiver (`windows-receiver/`)
- [ ] Windows installer / scripts / CI
- [ ] macOS receiver (`mac-receiver/`)
- [ ] Wire protocol (WCM1) - needs all receivers and the app to agree
- [ ] Documentation only

## How I tested it

<!-- The commands you ran and the real output (paste it). Say on what: phone model, Android version, Windows build,
     graphics card. Numbers for latency or CPU changes, with the phone's resolution. -->

```
```

## What I did NOT test

<!-- Be explicit: other GPUs (AMD/NVIDIA), Teams/Zoom/browsers, reboot, upgrade/uninstall/rollback, Wi-Fi, other phones,
     the Android app build, the Mac receiver... "Nothing else" is fine if it is true. -->

## Risks and what could break

<!-- For example: the Frame Server contract, installer rollback, backward compatibility with an older phone app or
     receiver, extra CPU. How would someone notice, and how do they undo it? -->

## Checklist

- [ ] The change is small and single-purpose.
- [ ] `windows-receiver\build.cmd` passes (if C++ changed) and the self-test prints `PASS` (if the source or decoder changed).
- [ ] I ran the checks in the "What to run" table of CONTRIBUTING.md for the area I changed.
- [ ] Documentation is updated (README, `windows-receiver/README.md`, `ENGINEERING_NOTES.md`) where behaviour or limits changed.
- [ ] Everything is in English (code, comments, UI strings, docs, commit messages).
- [ ] No binaries, certificates, keys, keystores, logs, traces or camera pictures are committed.
- [ ] If this changes install/uninstall, I tested install, upgrade, uninstall and a forced failure on a recoverable machine,
      or I say above which of these I did not run.
- [ ] If this changes the protocol, the app and every receiver still agree (or the handshake changes).
- [ ] I have the right to submit this code and I agree it is licensed under the MIT License (see `LICENSE`).
