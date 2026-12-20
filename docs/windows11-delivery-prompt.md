# Task: deliver Webcam Android for Windows 11 as one installer EXE

Self-contained brief for an AI coding agent working **on the Windows 11 test machine**. Read it fully before touching anything. You implement the Windows 11 delivery; the owner wants one installer EXE a non-developer can run.

## Situation

- **Machine:** Windows 11 25H2 (build 26200), Intel Core i7-1355U / Iris Xe, MSVC 14.44 and the Windows SDK installed, `adb` available. It is the owner's work machine: do not break what already works there.
- **Phone:** POCO F4 over USB (`adb`, one device attached; find its serial with `adb devices`), Android app installed and streaming. It serves **one TCP client at a time**. Wake it if it sleeps; `adb` cannot wake MIUI.
- **Repo:** `https://github.com/leolima77/android-webcam`, branch `feat/windows-receiver` (work from its current tip). Never touch `main`; never force-push.
- **No Mac access.** No Android SDK/JDK and no Xcode on this machine. The Android release APK and the 16:9 preset fix are done separately on the Mac (item 5 and part of item 6 below). **Unverified dependency:** whether that Mac has Android Studio or a JDK is not known (it has no Xcode). If it has neither, the signed APK blocks the "install the app on the phone" half of the goal; say so in the report.
- The Mac-side list (APK build, signing, 16:9 presets, a possible 1080p default) is in `docs/mac-session-pending.md`. Do not do those items here.
- **Windows 10** is out of scope for this brief, but the owner's decision is that it must end up working (see `docs/reference-project-review-prompt.md`). Record it as deferred, not dropped.
- Everything in the repo (docs, comments, UI) is in English now. Keep it in English.

## Read first, in this order

1. `windows-receiver/ENGINEERING_NOTES.md`: section 4 ("Critical assessment", what is unproven), section 5 ("How to measure, and the traps"), section 6 ("Open items").
2. `windows-receiver/README.md`.
3. `windows-receiver/install-win11.ps1`, `uninstall-win11.ps1`, `install-adb-forward-task.ps1`, `uninstall-adb-forward-task.ps1`, `connect-webcam.cmd`, `build.cmd`.
4. `windows-receiver/win11/virtual-camera.cpp`; `windows-receiver/receiver.cpp` (decoder selection around lines 159-230 and `deliverTexture` around line 425); `windows-receiver/source/camera_source.cpp` (lifecycle, format, pacing).
5. `app/src/main/java/dev/leonardo/webcam/FrameServer.kt` and `StreamService.kt` (read-only for you).

## Goal and honest acceptance for v1

A non-developer with a Windows 11 PC, the phone and a USB cable can:
1. Run **one EXE**, accept **one UAC prompt**, install.
2. Connect the phone and open the Android app. One-time phone setup is allowed: enable Developer options and USB debugging on the phone, accept the RSA prompt.
3. Pick **Webcam Android** in any Windows app and see the phone's video.

No OBS, no command line, no compiler, no separate scripts.

**Be honest about what v1 does not remove:** the one-time USB debugging on the phone; the OEM USB driver on some PCs (not bundled); the SmartScreen "unknown publisher" warning while the EXE is unsigned; fixed 1280×720 at 30 fps output; USB only. Do not claim "plug and play" beyond what is verified.

## The seven-item delivery plan, mapped to this task

| # | Item | Owner of the work |
|---|---|---|
| 1 | Validate the camera in real apps (Camera, Teams, Zoom, browser), close/reopen, reboot | **You** |
| 2 | Remove the silent GPU-decoding risk on AMD/NVIDIA | **You** |
| 3 | Package for users without a compiler: single installer EXE, prebuilt binaries, bundled adb | **You** |
| 4 | Make `adb forward` recovery automatic by default and cover the first connection after boot | **You** |
| 5 | Signed Android release APK with the English translation | Mac session, **not you** |
| 6 | Visible polish: waiting card, bilinear scaling (Windows); 16:9 preset fix (Android) | Waiting card and scaling: **you**. 16:9 preset: Mac session |
| 7 | Code-signing certificate, repository license | Owner's decision, **not you** |

## Item 2: GPU decoding safety (do this first)

`receiver.cpp` `deliverTexture` copies the decoded D3D11 texture to a staging texture and assumes the chroma plane is at `RowPitch * texture height`. That was confirmed only on the Intel driver. On AMD/NVIDIA it can produce corrupt chroma **with no error and therefore no fallback** (`ENGINEERING_NOTES.md`, section 4).

**Already implemented and tested before this brief (verify it, do not redo it):**
- `receiver.cpp`: in `auto` mode the GPU path is used only when the adapter behind the D3D11 device that feeds the decoder is Intel (PCI vendor `0x8086`, read from that device, so a hybrid Intel + NVIDIA laptop is judged by the adapter actually used). Any other vendor falls back to software with a log line. `WEBCAM_DECODER=hardware` (or `Decoder=hardware` in HKLM) still forces the GPU on any adapter. `WEBCAM_TEST_VENDOR=<hex>` fakes the vendor for tests only.
- Tested here: Intel `auto` → GPU; simulated AMD (`WEBCAM_TEST_VENDOR=1002`) `auto` → software; simulated AMD with `hardware` → GPU; `software` → software.
- `windows-receiver/tools/chroma-check.cpp` (built by `build.cmd`): encodes a 1280×720 picture with known colours, decodes it in software and on the GPU through the real receiver and compares. Intel Iris Xe result: identical (max difference 0). Negative control: with the chroma offset deliberately wrong (+16 rows) it fails (chroma difference 219). **Limit:** this Intel driver does not pad the texture (texture 1280×720, row pitch 1280, measured), so the padded-height case is not exercised here, and a pass says nothing about other adapters.

What is left for you in item 2:
- Run `build\chroma-check.exe` and the `source-selftest`, and re-run `build\camera-client.exe 40` and `build\latency-probe.exe 300` with the installed build; GPU use on Intel must not regress (about 6% of a core on the Frame Server).
- Do not remove the vendor gate on the strength of a passing chroma check. It can be relaxed for a vendor only after `chroma-check.exe` passes on real hardware of that vendor.
- State clearly in the report and release notes that AMD/NVIDIA were not tested, and that software decoding costs about 150% of a core at a 4000×2250 phone stream (the bounded queue keeps the delay low, but the frame rate may drop).

## Item 3: single installer EXE

Use **Inno Setup 6** (free). If it is not installed, **ask before downloading or installing it**. Keep the `.iss` script and any helper source in git (e.g. `windows-receiver/installer/`); build to `dist\WebcamAndroid-Setup-<version>.exe`; add `dist/` to `.gitignore`. Do not commit binaries.

The current scripts are the behavioural spec. The EXE (plus helper exe if needed) must:
- Need **one UAC elevation**, copy `webcam-source.dll` and `virtual-camera.exe` to `C:\Program Files\AndroidWebcam`, register the CLSID in HKLM and create the system-lifetime camera "Webcam Android" (same effect as `virtual-camera.exe install "<dll>"`), then check that Windows lists it.
- Be **idempotent on upgrade**: identical files are skipped; a different DLL is backed up, Frame Server stopped with retries and confirmed `Stopped`, then replaced; on failure restore the backup or, for a failed fresh install, remove the camera, the HKLM CLSID, the scheduled tasks and the files.
- **Exercise the fresh-install rollback for real** (force a failure) — it never ran, only the upgrade rollback did by accident.
- **Uninstall** removes the camera, the HKLM CLSID, the installed files, the tasks, shortcuts and helper processes; it must also succeed when the camera is already gone.
- Not change the machine's PowerShell execution policy, and not require Python, OBS, a compiler or any user-run script. **Reuse the existing PowerShell scripts instead of porting them to Pascal:** the installer may embed `install-win11.ps1` / `uninstall-win11.ps1` and run them as a child process with `powershell -NoProfile -ExecutionPolicy Bypass -File ...` (the bypass is per process). Their exit code decides success or rollback. Their backup, retry and rollback logic is already tested; keep it in one place.
- Log to `%ProgramData%\AndroidWebcam\`. Support silent install/uninstall switches (Inno Setup gives `/VERYSILENT`) for your own test cycles.
- Name "Webcam Android", version `0.1.0`.

**adb.** Bundle the unmodified Android platform-tools binaries (`adb.exe`, `AdbWinApi.dll`, `AdbWinUsbApi.dll`) in the install directory so the installer works offline. Record the source URL, version and SHA-256, and add a `THIRD_PARTY_NOTICES` file with adb's Apache-2.0 notice. Do **not** bundle OEM USB drivers. If `adb devices` shows nothing or `unauthorized`, tell the user exactly what to do (phone steps; OEM driver note).

**Signing hook (item 7 is not yours).** Do not buy or request certificates and do not add a license. Add optional signing support (environment variables or an Inno Setup preprocessor define that runs `signtool` with a timestamp URL) and document it. Without a certificate the output is unsigned: UAC shows an unknown publisher and SmartScreen warns ("More info" → "Run anyway"). Put that in the release notes.

Make the EXE the primary install path in `README.md`; keep the PS1 scripts documented as the development fallback. Do not modify the Windows 10 scripts (`install.ps1`, `uninstall.ps1`, PnP package).

## Item 4: automatic `adb forward` by default

Today recovery is optional and manual: `install-adb-forward-task.ps1` reacts to the phone being unplugged but **not to the first connection after a reboot** (no trigger fires when the phone is plugged in later); `connect-webcam.cmd` is manual.

**Already written and tested before this brief:** `windows-receiver/adb-forward-helper.ps1`. A single hidden helper replaces the event-based task: it blocks inside `adb wait-for-device`, creates `forward tcp:9000 tcp:9000`, blocks inside `adb wait-for-disconnect`, and starts over. No polling, so it also covers "first plug after boot". Tested here: `-Once` recreates a removed forward and is idempotent; the loop idles at ~0 CPU; a second copy exits at once (named mutex); stopping the helper leaves the forward in place.

**adb selection rule (important):** an adb *client* of a different version than the running adb *server* makes the client kill and restart that server, which would break Android Studio or any other tool the user has open. So the helper:
1. if a server already listens on 5037, uses **the same `adb.exe` that started it** (found from the process); if that path cannot be read it does nothing and logs why;
2. only when no server is running does it use the **bundled adb** (`-BundledAdb`), which starts one;
3. never runs `adb kill-server`, directly or implicitly. A separate private adb port was considered and rejected: USB access is exclusive per adb server, so a second server may not see a phone the first one holds. Verify this claim before relying on it elsewhere.

What is left for you:
- Install it per user without relying on the elevated installer's identity: **default to one `HKLM\Software\Microsoft\Windows\CurrentVersion\Run` value** that starts `powershell -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File <install dir>\adb-forward-helper.ps1 -BundledAdb <install dir>\adb.exe` (runs for every user, non-elevated, no scheduled-task identity problems when a standard user elevates with another administrator's credentials). `-ExecutionPolicy Bypass` applies to that one process and does not change the machine policy. The owner has not confirmed this choice; if you prefer a per-user scheduled task, use Inno Setup's `runasoriginaluser` and justify it. Remove the old `AndroidWebcam-AdbForward` task if present.
- Start it right after install for the current user, and make the uninstaller stop it **and its `adb.exe wait-for-disconnect` child** (stopping only the PowerShell process leaves that child running, observed). Never stop the adb server itself.
- Choose the helper's hidden-launch method so no console window flashes at logon (verify with a reboot).
- Test: reboot (ask the owner first), first plug after boot, unplug/replug, a different-version adb already running on 5037 (it must survive), adb server stopped by hand then phone replug, an `unauthorized` phone, two devices attached (message, no crash), and a standard user elevating with another account.

## Item 1: validation matrix (baseline now, final after the EXE)

Record a table: app/tool, what was done, duration, result, evidence (trace log lines, `camera-client` output). "Validated" means it was observed and recorded; anything else is INFERRED/UNKNOWN.

**An agent cannot see a picture inside Teams, Zoom or a browser.** Split every row into two columns:
- *Agent-verified:* `build\camera-client.exe <seconds> --save <file>.bmp` (new) saves a real frame as seen through the Windows camera stack; the delivery rate, sample age and the System log (no `Application Error` on `svchost.exe_FrameServer`, no event 7034) are evidence. Look at the saved frame yourself if you can open images; otherwise ask the owner. Delete saved frames afterwards: they may contain the owner's face or room.
- *Owner-confirmed:* for Camera, Teams, Zoom and the browser, prepare a short script for the owner ("open app, choose Webcam Android, tell me: picture visible yes/no, colours right yes/no") and mark each row `OWNER-CONFIRMED` only after the owner answers. Until then the row is `UNKNOWN`. Do not write "validated" for an app whose picture nobody looked at.

- Apps: Windows Camera, Microsoft Teams, Zoom, a browser (Edge or Chrome) on a camera test page.
- Sessions: first open; close and reopen the camera 5 times; switch between apps; phone unplugged/replugged while an app holds the camera; app opened with no phone (must show the placeholder, not crash); after a reboot.
- After each session check the System log for `Application Error` on `svchost.exe_FrameServer` and event 7034. Use the trace marker (`C:\Users\Public\awebcam-trace.enable`) for detail and **delete it after use**.
- Use the EXE (uninstall the old copy first) for the final matrix. Tell the owner before uninstalling/reinstalling since they use the camera.

## Item 6: visible polish (time-box: about 3 hours total, only after items 2-4 pass)

- **Waiting card** instead of the animated gradient: a static, readable NV12 frame (e.g. dark background, "Waiting for phone… Open the app and connect the USB cable" drawn from a small embedded/generated bitmap — no font engine). It must keep delivering at 30 fps and keep the Frame Server contract. If it risks stability or takes more than ~2 hours, keep the gradient and record why.
- **Bilinear scaling** instead of nearest-neighbour: do it only if it is simple and measured CPU stays low (compare Frame Server CPU at a 4000×2250 phone stream; run `source-selftest`). Otherwise leave it and record why.
- Output stays **1280×720 at 30 fps**. Do not add 1080p negotiation.

## Out of scope: do not do these

Wi-Fi, mDNS, pairing, authentication; Windows 10 / Softcam / PnP package; macOS native camera; multi-client phone server; PC-to-phone control channel; 1080p/4K output; Microsoft Store/MSIX; buying certificates; choosing or adding a LICENSE file; changing `docs/reference-project-review-prompt.md`; modifying `app/`, `mac-receiver/`. No unrelated refactoring. Do not fix the phone's 16:9 preset here (Mac session); mention it as a pending Android dependency.

## Critical cautions

- **The phone is single-client.** Before any measurement or preview, close Camera, Teams, browsers holding the camera, close `webcam-android.exe`, wait ~10 s for the source to release the phone. The Frame Server may still hold the DLL: stop it with retries.
- **The Frame Server runs the DLL in session 0.** No console, no UI, no adb calls from the DLL. A driver bug in the GPU decoder there takes the camera down for every app on the machine — that is why item 2 comes first.
- **Do not leave tracing enabled** and never commit logs, traces, certificates, keys, `build/` or `dist/`.
- **Installer safety.** Touch only its install directory, its own CLSID registration, its own camera and its own tasks. Never delete or alter unrelated registry keys, services or files.
- **Ask before:** installing Inno Setup or any large download; rebooting; changing HKLM outside the installer's own registration; changing Windows privacy/security settings; pushing to Git or creating a GitHub release/uploading binaries. Commit locally in small English-message commits on `feat/windows-receiver`; push only when the owner asks.
- **Background load** (OneDrive, SupportAssist) distorted earlier measurements. Record it with the numbers.
- **Never claim a validation you did not perform.** Earlier work already reported a wrong CPU figure and a premature "fixed" for the Frame Server crash; do not repeat that.

## Order of work

0. Read, check tools (MSVC, SDK, Inno Setup, adb, phone), run the **baseline** validation (Item 1, first four apps/sessions as far as possible) and report it.
1. Item 2 (GPU safety) + selftest + measurement before/after.
2. Items 3 and 4 (EXE, bundled adb, forward automation, uninstaller, rollback tested for real).
3. Item 1 final matrix through the installed EXE.
4. Item 6, time-boxed.
5. Docs: README (EXE primary), release notes (what is validated and what is not, SmartScreen note, one-time phone steps, OEM driver note, signing instructions), update `ENGINEERING_NOTES.md` with the new measurements and open items.

## Definition of done

- A single `dist\WebcamAndroid-Setup-0.1.0.exe` installs on this machine with one UAC prompt, creates the camera, installs the forward automation, and passes the final validation matrix.
- Upgrade, uninstall and fresh-install rollback were run for real; the camera survives a reboot without reinstalling.
- After a reboot and logon, plugging the phone in produces the phone picture in the camera with no command line.
- No new crash of the Frame Server in any session; trace disabled.
- README, release notes and `ENGINEERING_NOTES.md` updated; all commits on `feat/windows-receiver`, nothing pushed unless asked.

## Report format at the end

1. What changed: files and commits.
2. Validation table with exact results and evidence; exact command outputs (copy, do not summarize).
3. What was **not** validated or remains a known risk (AMD/NVIDIA, Teams/Zoom/browser picture, SmartScreen with signing, others' PCs).
4. Decisions you made and anything you need from the owner.
