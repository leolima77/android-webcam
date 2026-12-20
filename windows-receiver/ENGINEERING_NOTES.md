# Windows receiver: findings, measurements and open issues

Written on 2026-12-20 after bringing the Windows 11 system camera up. It records what was found, how it was measured, what was fixed, and, deliberately, what is still weak. `README.md` says how to use the project; this says what to distrust.

**Test bed (everything below comes from this one setup):** a Dell laptop (Intel Core i7-1355U, 10 cores / 12 threads, Intel Iris Xe), Windows 11 25H2 build 26200, MSVC 14.44, one Xiaomi phone (POCO F4) over USB with adb 37.0.4, phone resolutions 2592×1952, 2400×1080 and 4000×2250 at 30 fps. No other machine, GPU vendor, phone or Windows version was tried.

## 1. State in one paragraph

On Windows 11 the "Webcam Android" camera installs with one command, survives a reboot, shows the phone in the Camera app at 30 fps with no growing delay, and no longer crashes the Frame Server when an app is reopened. It uses about 6% of one core at 4K with GPU decoding. Teams, Zoom and browsers were opened by the user but I did not see their picture; the Windows 10 driver path was not touched or re-tested; the Android app was not rebuilt after its text was translated (no JDK/SDK on this machine).

## 2. Problems found, causes and fixes

| # | Symptom | Cause | Fix | Evidence |
|---|---|---|---|---|
| 1 | `virtual-camera.exe install` said `MFCreateVirtualCamera is not available` on a build 26200 machine | The function is exported by `mfsensorgroup.dll`, not `mf.dll`; the check looked in the wrong DLL | Load `mfsensorgroup.dll` | `dumpbin /exports` on both DLLs |
| 2 | `IMFVirtualCamera::Start` failed with `0x80004002` (E_NOINTERFACE) | The Frame Server creates the registered CLSID as an `IMFActivate` and calls `ActivateObject`; the class factory returned the media source directly | `Activator` class implementing `IMFActivate` | install succeeded after the change; `source-selftest` covers it |
| 3 | Camera listed but no picture, and the Frame Server crashed (`0xcfffffff`) about 20 s after `Start` | Samples were stamped with a clock starting at 0. The Frame Server discards them and its watchdog fires. Also missing: `IMFMediaStream2` | Stamp with `MFGetSystemTime()` plus `MFSampleExtension_DeviceTimestamp`; implement `IMFMediaStream2` | picture appeared, and no crash occurred in the sessions that followed until an app reopened the camera (problem 4) |
| 4 | Frame Server crashed again 20 s after an app **reopened** the camera (3 crashes in the trace; 3 more with the same signature happened before tracing existed, and I assume, without proof, that they had the same cause) | On close the Frame Server only sets the stream to `STOPPED`; on reopen it calls `Start` on the same source. The source returned early because its stream was still running, so it never sent `MEUpdatedStream` or a new `MEStreamStarted`; the Frame Server waited and fail-fasted | `Start` announces the stream with `MEUpdatedStream` after the first call and always queues `MEStreamStarted`; stale requests are dropped on `STOPPED` | each crash is 20.0-20.5 s after a repeated `Source.Start` that logged no `Stream.start`; after the fix, 5 close/reopen cycles with no crash; `source-selftest` failed before the fix and passes now |
| 5 | Picture delay growing to 5-10 s at a high phone resolution | The PC consumed fewer frames than the phone sent, so the backlog grew (see section 3) | GPU decoding, a socket-reader thread and a bounded queue that skips to the newest keyframe | drift measurements below |
| 6 | Measurements and other clients were cut off after ~30 frames | The phone serves one client at a time and a new client replaces the old one, but the source kept its connection after every app had closed | The source holds the phone only while the Frame Server requests samples and releases it 8 s after the last request | log shows `Stream.idle ... phone released` 8 s after requests stop; 0 clients on the phone afterwards |
| 7 | Camera falls back to the test pattern after the cable is reconnected | `adb` drops port forwards on disconnect and nothing restores them | `connect-webcam.cmd` (manual, one-shot) and an optional per-user scheduled task triggered by the USB removal event | forward was back the instant the device returned |
| 8 | Installer failed intermittently | `Stop-Service FrameServer` can fail or time out while Teams, Edge or the Camera app hold the camera; deleting a loaded DLL raises `UnauthorizedAccessException`, which was not caught | Retry the stop up to 5 times and confirm `Stopped`; catch both exception types; skip copying identical files | upgrade, uninstall and fresh install all ran for real |
| 9 | Frames arrived unevenly (gaps of 32 and 47 ms at an average of 30 fps) | `sleep_until` follows the ~15.6 ms system timer tick | High-resolution waitable timer for the pacing thread | section 3.4 |

## 3. Measurements

How to repeat them: `build\camera-client.exe` and `build\latency-probe.exe` (built by `build.cmd`, sources in `tools\`). Both need exclusive access to the phone; see section 5.

### 3.1 Decode throughput, `latency-probe`, 300 frames from the phone

"Drift" is wall-clock time minus the stream's own clock: zero means the PC keeps up, and growth is delay accumulating.

| Phone resolution | Decoder | Frames/s the PC processed | Drift | CPU of the receiver |
|---|---|---|---|---|
| 2592×1952 | software | 16-21, later down to ~8 | grew to 9-11 s in 19 s (~0.5 s per second) | 106-142% of a core |
| 2400×1080 | software | 30 | -0.02 s, constant | 52-64% |
| 2400×1080 | GPU | 30 | -0.1 s, constant | 2-5% |
| 4000×2250 | software | 30 | -0.03 to -0.06 s, constant | 149-162% |
| 4000×2250 | GPU | 30 (2 runs) | -0.15 s, constant | 2-4% |

### 3.2 Bounded queue, simulated slow consumer (60 ms per frame, about 16 fps), 2400×1080 GPU

| Queue | Drift after 17 s | Behaviour |
|---|---|---|
| unbounded (old behaviour) | 8.85 s and still growing | |
| bounded at 8 packets | 0.05-0.15 s | 17 skips to a keyframe, each dropping 15-16 packets |

### 3.3 Whole path, `camera-client`, 4000×2250 phone, GPU decode inside the Frame Server

| Metric | Result |
|---|---|
| Delivery | 30.0 fps (901 frames in 30 s and about 1200 in 40 s; 6 runs) |
| Age of a sample when the client receives it | median 0.5 ms; maximum 1.2 to 12.1 ms |
| Frame Server CPU (14 samples, 1.5 s apart) | mean 6%, maximum 18% of one core; working set 255 MB |
| Client reader CPU | mean 1% |

### 3.4 Frame pacing, same setup, 40 s runs

| Gap between frames | Before the timer fix (3 runs) | After (3 runs) |
|---|---|---|
| median | 32.4 ms | 33.3 ms |
| p95 | 39.9-47.3 ms | 33.8-34.0 ms |
| p99 | 48.3-49.5 ms | 34.1-34.4 ms |
| maximum | 53.7-54.4 ms | 34.6, 44.9 and 57.9 ms |

## 4. Critical assessment

**Things I got wrong along the way**

- My first decode analysis measured the CPU of the calling thread only. The software H.264 decoder works on its own threads, so it showed 4-6% and I concluded the PC was *not* decode-bound. Measuring the whole process (about 125-140%) reversed that conclusion. A wrong number was reported to the user for a while.
- The first "fixed" claim for the Frame Server crash was premature. The timestamp fix (problem 3) was checked with single open/close sessions, so it did not exercise the reopen path (problem 4), and the crash came back after the reboot. The selftest now covers reopen, but the lesson is that "the picture appears" is not the same as "the lifecycle is right".
- A number of test runs were wasted or invalidated because something else held the phone's single client slot (the Camera app, Edge, or the Frame Server itself). That is a property of the design, not a one-off, and it will confuse anyone who measures without knowing it.
- A few shell edits mangled files (`sed -i` in Git Bash drops carriage returns; one run removed a linker library by mistake). The build caught the second; check line endings after scripted edits.

**Things the data does not support, or supports weakly**

- **"Software decoding cannot keep up" is not established.** At 2592×1952 it managed 16-21 fps; later at 4000×2250, which has almost twice the pixels, it held 30 fps at about 1.5 cores. Those results contradict each other if the load were constant. The machine was visibly busy (a later sample showed OneDrive at 91%, Dell SupportAssist at 79%, machine-wide CPU averaging 51%), and it may have been throttling, but I did not verify either for the earlier runs. What *is* established: software decoding sat near the limit and the delay appeared whenever it fell behind; GPU decoding needs about 50 times less CPU and had headroom in every run.
- **Small samples.** Three to five runs per condition, one machine, one phone, one afternoon, no confidence intervals. Differences of a few percent are noise. The large effects (drift growing versus flat, p99 of 49 ms versus 34 ms, 60% versus 3% CPU) are far outside that noise.
- **The bounded queue was tested only with an artificial slow consumer** (a `Sleep` in the callback), not with a genuinely overloaded decoder. The threshold of 8 packets was picked once and not tuned. Under real overload the cost is a visible jump of up to a second whenever it skips; nobody has looked at how that feels.
- **The 20-second watchdog is an inference.** The pattern (every crash 20.0-20.5 s after an un-answered `Start`, gone after answering it, reproducible in a regression test) is strong, but Microsoft does not document that behaviour, and the crash signature `0xcfffffff` at a fixed `ntdll` offset carries no detail of its own. No crash dump was ever read.
- **End-to-end latency (what happens in front of the camera until it is on screen) was never measured.** The 0.5 ms "sample age" is only the last hop. A real figure needs a clock on the phone's screen and a screen capture; the encoder, USB, adb forward and decoder stages each add some, and I can only say the delay no longer *grows*.
- **Teams, Zoom and browsers.** The Windows camera privacy log shows the Camera app, Teams and Edge opened the camera during the tests, and the Frame Server stayed up while they did, but I did not see their picture and the user did not report details. Treat those as untested.
- **The GPU path is validated on Intel only.** `deliverTexture` copies the decoded texture to a staging texture and finds the chroma plane at `RowPitch * texture height`. That layout is an assumption that holds on this Intel driver; other drivers may pad differently, and the failure mode would be a wrong picture (corrupt chroma) with **no error and therefore no fallback**. It needs a run on AMD and NVIDIA before it is trusted. **Mitigation added:** in `auto` mode the GPU is now used only on Intel adapters, and `build\chroma-check.exe` compares GPU and software output byte for byte (Intel Iris Xe: identical; with the offset deliberately wrong it fails). This Intel driver does not pad the texture (1280x720 texture, row pitch 1280), so the padded-height case has still never been exercised.
- **The software fallback was never triggered by a real GPU failure**, and the `HKLM\SOFTWARE\AndroidWebcam\Decoder` override was never exercised (the environment-variable override was).
- **Rollback of a failed fresh install** has not run for real; only the upgrade rollback did, by accident.

**Design weaknesses that remain**

- **The GPU decoder now runs inside the Frame Server service.** A driver bug there takes down the camera for every app on the machine, not just ours. The only escape hatch is the registry value, which needs administrator rights to set.
- **The phone is a single-client resource.** Any second client (the preview, a probe, a second PC) cuts the first one off, and the source reconnects every second while it still has demand, so two clients can fight. Releasing after 8 s idle softens it but does not remove it; `adb reverse` or a multi-client server on the phone would, and both are changes to `app/`, which this work did not touch.
- **Reopening shows the test pattern briefly** while the source reconnects (the log shows the phone connected within ~15-100 ms and the GPU decoder ready ~100 ms later, plus up to one keyframe interval). I have not looked at it on screen.
- **The output is always 1280×720 at 30 fps** whatever the phone sends, so a 4K phone setting buys nothing visible and costs battery, heat and USB bandwidth. Scaling is nearest-neighbour. `1080p` or `720p` on the phone is still the sensible setting; 4K merely no longer causes delay.
- **The 1080p preset sends 2400×1080**, which is not 16:9 (a known item from the Android app's own notes) and is letterboxed.
- **Tracing is world-controllable.** The service writes `C:\Users\Public\awebcam-trace.log` when `awebcam-trace.enable` exists there, and any local user can create that file. A local user could also pre-create the log as a link to redirect the service's append. The impact is small (the service is Local Service and the content is not sensitive) but tracing should stay off except while diagnosing. It is off by default and the marker is deleted after use.
- **Hard-coded policy:** 8 s idle release, 8 queued packets, 90-packet hard limit, 15 s wait for the camera to be listed. None is configurable or tuned.
- **No automated tests beyond `source-selftest`**, which covers the source (format, timestamps, activation, reopen) but not the receiver, the GPU path, the installer or the Frame Server integration. Everything else was checked by hand on one machine.
- **Build and install only on this machine.** No CI, MSVC only, and the Windows 10 scripts (`install.ps1`, the PnP/UMDF package) were not run or re-validated in this work.

## 5. How to measure, and the traps

1. Build: `.\build.cmd` produces `build\latency-probe.exe` and `build\camera-client.exe`.
2. **Get exclusive access to the phone.** Close the Camera app and any browser or Teams tab that has the camera, and wait about 10 seconds so the source releases the phone. To check who has the camera: the registry key `HKCU\Software\Microsoft\Windows\CurrentVersion\CapabilityAccessManager\ConsentStore\webcam` lists apps with `LastUsedTimeStop` not later than `LastUsedTimeStart` while they are using it.
3. Decode headroom: `.\build\latency-probe.exe 300`, optionally with `WEBCAM_DECODER=software` or `hardware`, `--queue N`, `--slow-ms N`.
4. Whole path: `.\build\camera-client.exe 40`. It needs the camera installed and the phone streaming; it does not need exclusive access, because it goes through the Frame Server like any app.
5. Frame Server CPU: sample the `FrameServer` service's process while the client runs, with the WMI counter `Win32_PerfFormattedData_PerfProc_Process` (the process's `TotalProcessorTime` returned 0 for the service when read without administrator rights).
6. Frame Server behaviour: create `C:\Users\Public\awebcam-trace.enable`, use the camera, read `C:\Users\Public\awebcam-trace.log`, delete the marker. Crashes show up as `Application Error` events for `svchost.exe_FrameServer` (and event 7034 in the System log).
7. Always record the machine's background load with the numbers; it is the main confounder here.

## 6. Open items, in the order I would do them

1. Run the GPU path on AMD and NVIDIA (or at least add a pixel check of the chroma plane in the selftest) before relying on it. This is the biggest unverified risk.
2. Watch Teams, Zoom and a browser tab with the camera for several minutes each, including opening and closing, and record the result.
3. Measure end-to-end latency with a clock on the phone's screen.
4. Run the fresh-install rollback for real (force a failure) and the registry `Decoder` override.
5. Decide whether the single-client limit on the phone is acceptable, or change `app/` to allow more than one client or to use `adb reverse`.
6. Tune or expose the queue and idle thresholds once real overload behaviour has been looked at.
7. Add automated checks for the receiver and the installer, and a second machine.

## 7. Installer EXE (Inno Setup): what was tested

`dist\WebcamAndroid-Setup-0.1.0.exe`, built by `installer\build-installer.ps1`. All on this machine (Windows 11 build 26200, one phone), silent mode (`/VERYSILENT`), one UAC prompt each time:

| Test | Result |
|---|---|
| Upgrade over the existing script install | Exit 0. Installed DLL hash equals the build. Run key and helper present. The helper picked the adb of the already-running server (winget platform-tools), not the bundled one. |
| `camera-client 8 --save` through the installed camera | 30.0 fps, sample age p50 0.6 ms, frame saved; no FrameServer crash or 7034 in the log. |
| Same installer again (idempotent) | Files reported "already up to date"; exactly one helper and one adb wait child afterwards (the old helper was stopped first). |
| Uninstall | Camera, CLSID, Run value, Uninstall entry and helpers gone; the adb server and the `adb forward` stayed. |
| **Fresh-install rollback, forced** (a throw-away installer, version 9.9.9, carrying a text file named `webcam-source.dll`) | `IMFVirtualCamera::Start failed (0x800700C1)`; the script rolled back; Setup exit code 3; afterwards no CLSID, no camera, no files, no Run value, no Uninstall entry, no helper. This was the first time that rollback ran for real. |
| Install, then uninstall, with the final script | Exit 0; folder, CLSID, Run value and helper all gone. |

Problems found while testing, and fixed:
- Uninstall left an empty `C:\Program Files\AndroidWebcam`. Setup did not own the folder (the install script creates it first, and a custom `UninstallFilesDir` made it worse). Fixed with a `[Dirs]` entry with `uninsalwaysuninstall` and by keeping `unins000.exe` in the app folder.
- A first run of the forced-failure installer exited with code 2 and wrote no log or install-script entry; the same command repeated exited with code 3 and the full rollback. I did not find the cause of the first exit (a dismissed or timed-out UAC prompt is the likely one, unverified).
- Starting Setup with `Start-Process -Wait` never returns, because Setup starts the hidden helper, which keeps running. Wait on the Setup process instead.

Not tested (do not claim):
- A **reboot** (Run key at logon, no console flash), **first plug after boot**, unplug and replug with the helper running, an adb **server of a different version** already on port 5037, an adb server stopped by hand, an `unauthorized` phone, two phones, a **standard user elevating with another account**.
- **Signing** (no certificate), SmartScreen with a signed EXE, any other PC, Windows 10.
- Teams, Zoom and a browser through the installed camera (see item 1 in `docs/windows11-delivery-prompt.md`: the owner must look).
- The installer does not detect or install an OEM USB driver.

Weak spots:
- The installer depends on Windows PowerShell 5.1 being runnable (AppLocker or constrained-mode policies could block it) and on WinRT camera enumeration working in the install script.
- Stopping the helper before an upgrade also stops an adb server that lives in the install folder (its forward is lost until the helper restarts).
- Pinned adb hashes mean an adb update needs a deliberate edit of `build-installer.ps1` and `THIRD_PARTY_NOTICES.txt`.
