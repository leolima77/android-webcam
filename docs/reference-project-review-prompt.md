# Task: critically assess what is worth (or not) taking from a reference project

This is a self-contained prompt for an AI analyst that has no access to the conversation that produced it. The suggestions it asks you to judge come from an earlier analysis by another AI. That analysis read the reference project's code and issues but did not build or run it.

You are a senior engineer reviewing another AI's proposal. Your job is to **analyse and recommend, not implement**. Do not modify files in the repository, do not commit or push, do not install anything and do not run anything that changes the system. You may read files, run read-only commands and consult public documentation (cite your sources).

## Required stance

The earlier analysis was written by another AI and **may be wrong**. Do not be agreeable. Label every claim as **VERIFIED** (you read the code or the source and confirmed it), **INFERRED** (it follows logically but you did not confirm it) or **UNKNOWN**. List every weakness you find in the earlier analysis, with evidence, including items it overstated; do not invent weaknesses to reach a count, and say so if you find fewer than five. Prefer "not worth doing" to a weak recommendation. Do not trust READMEs; trust the code.

## Our project (the target of the improvements)

Repository `https://github.com/leolima77/android-webcam`, branch `feat/windows-receiver`, pinned at commit `397cce53ec90684f5713ed1c8ff3a7beb419ee63` (only `docs/reference-project-review-prompt.md` differs from `912036a`). Read that tree and state the commit SHA you read. It turns an Android phone into a webcam. Read `windows-receiver/ENGINEERING_NOTES.md` first (especially section 4, "Critical assessment") and then `windows-receiver/README.md`; do not state the figures in this prompt as stronger than section 4 supports.

**Product goal.** The owner wants a plug-and-play experience like Camo, DroidCam or XSplit Connect: install, connect, and the camera appears, without OBS, adb commands or developer steps. Today the product still depends on `adb forward`, USB debugging and a manual installer, and Wi-Fi pairing (QR code) was discussed but not designed. Weigh every candidate against that goal: an item that does not move toward it, or that adds complexity without helping plug-and-play, should lose to one that does.

- **Android app** (`app/`, Kotlin): Camera2 to MediaCodec H.264 through an input surface, foreground service with a wake lock. `FrameServer.kt` accepts **one client at a time** (a new client replaces the old one) and listens on loopback only in "USB only" mode. When the client leaves, the app **keeps capturing and encoding**.
- **WCM1 protocol** (TCP through `adb forward tcp:9000`): handshake `WCM1`, packets `[int32 len][uint8 flags][int64 ptsUs][Annex-B payload]`, big-endian. It is one-way: there is no PC-to-phone control channel.
- **Windows** (`windows-receiver/`, C++): `receiver.cpp` has a reader thread, a bounded queue that skips ahead to a keyframe, and GPU (D3D11) decoding with a software fallback. `source/camera_source.cpp` is a COM source loaded by the Windows **Frame Server** service on Windows 11 (`MFCreateVirtualCamera`). The output is **always NV12 1280×720 at 30 fps**, downscaled with nearest-neighbour. With no phone it shows an animated gradient. It releases the phone after 8 s without Frame Server requests.
- **Windows 10**: the PnP/UMDF path depends on driver signing and is **not solved**.
- **Mac**: Swift receiver plus OBS. There is no native virtual camera.
- **Measured on this machine** (one Intel laptop, one phone, Windows 11): the whole camera delivers 30 fps with the GPU at about 6% of one core. The measurements are in `ENGINEERING_NOTES.md`.
- **The repository has no license file.**

## The reference project

`https://github.com/soubhagyajit/Android-Webcam-Project` (license **GPL-3.0**), pinned at commit `4f9722d3e49d3d86cb48a0137886c5b060b6b15b` (`master`). `AWA/` is a Kotlin Android app, `CLIENT/tauri-client/` is a Tauri/Rust client, and the virtual camera is **Softcam** (`https://github.com/tshino/softcam`, MIT, DirectShow), pinned at commit `9f249cf8620a52f4f43a18fb91c8120aeeee5b3b` (`main`). Record the SHAs you actually read. Main files:

- `AWA/app/src/main/java/com/soubhagyajit/awa/server/VideoStreamServer.kt`
- `AWA/app/src/main/java/com/soubhagyajit/awa/viewModel/CameraView.kt`
- `CLIENT/tauri-client/src-tauri/src/{vc_windows.rs, sender.rs, mjpeg.rs, adb.rs, installer.rs}`
- Issues #7, #8, #17, #23 (an open pull request from a contributor) and #25.

## Candidates to assess (from the earlier analysis)

For each one, the earlier claim is in quotation marks and the questions say what you must answer. The earlier analysis is not attached: its quoted numbers (for example "about 1 s on reconnect" or "5.5-6.1 ms of `swscale`") are unverified assertions, not inputs; treat them as hypotheses and label them UNKNOWN unless you verify them in code or documentation.

1. **A waiting card with text, and holding the last frame for about 2 s.** Today our source switches at once to a gradient with no explanation. What is the real cost? How does reconnecting the phone affect what the user sees? Is there a risk of misleading the user with a frozen frame?
2. **Make the phone stop the camera and the encoder when there is no client.** "Saves battery and heat, costs about 1 s on reconnect." Is that measured or assumed? How can the missing client be detected without false positives? What is the effect on the keyframe at connect time and on the latency of the first picture? How do we avoid flapping when the Frame Server opens and closes the camera?
3. **Accept more than one client in `FrameServer.kt`.** How do we keep two clients from degrading each other (queues, backpressure, keyframes)? What changes in the failure model? Does it justify the complexity?
4. **Configurable output (720p/1080p).** What are the implications for the Frame Server contract (media types, renegotiation, scaling cost, quality of nearest-neighbour scaling)? Which apps really benefit?
5. **A PC-to-phone control channel** (zoom, exposure, camera, flash, battery and temperature telemetry). Propose a design compatible with WCM1 and discuss authentication and attack surface, above all if Wi-Fi is ever added. The reference does this through an unauthenticated HTTP API.
6. **Softcam (DirectShow) as an option for Windows 10.** "It solves the driver-signing problem." Check public sources for which apps (Windows Camera, Teams, Zoom, Chrome, Edge, OBS) can see a DirectShow camera and a `MFCreateVirtualCamera` camera. Assess the failure model and blast radius (app process versus a shared service), 32/64-bit, registration with an absolute path, and whether keeping two implementations is worth it.
7. **Only if Wi-Fi is added:** mDNS discovery. Does it justify any work now?

Also propose items the earlier analysis **left out**, and say whether any of the seven should be dropped.

## Claims from the earlier analysis that you must verify

- The reference's Ktor server listens on `0.0.0.0` (it was claimed that `embeddedServer(CIO, port)` defaults to that) and has no authentication or protection against requests from web pages. Is that exploitable against `localhost:8080` through `adb forward`? Take into account what current browsers do to restrict access to the local network.
- The reference's H.264 path converts every frame to BGR24 at full resolution and makes extra copies, and the extrapolation "4K cannot sustain 30 fps" from the numbers in pull request #23 (720p, 5.5-6.1 ms of `swscale`). Is that linear extrapolation valid?
- The reference decodes sequentially, with no bounded queue, so it has the same growing-delay defect that we fixed. Confirm this in `sender.rs`.
- The reference saves battery through an on-demand lifecycle (a 15 s lease, and the RTSP camera released 2 s after the last viewer). Confirm this in the code and say what it actually switches off.

## Constraints

- **License.** The reference is GPL-3.0 and our repository has no LICENSE file, so all rights are reserved by default. Do not propose copying its code. Reading the reference before writing an independent implementation is not a clean-room process: describe each idea and the observable behaviour from public documentation, not the reference's structure or expression, and say explicitly where there is a risk of contamination. Recommend whether we should pick a license, which one, and whether that choice conflicts with ever reusing GPL-3.0 code from the reference.
- **Scope and capacity.** We have one test machine and one phone, and you have no access to either. Every recommendation must say how it would be **tested** here, and anything that depends on running or measuring must be labeled INFERRED or UNKNOWN, not VERIFIED.
- **Targets.** Do not break what works on Windows 11. The Windows 10 path (`install.ps1`, the PnP/UMDF package) is **unverified**: it was not re-tested in the recent work and depends on driver signing, which is not solved (`ENGINEERING_NOTES.md`, section 4). Treat it as not working until proven otherwise; any change to it must be recorded, and it is at most a defer/drop candidate. Any change to `app/` must stay compatible with receivers that are already installed.
- **Privacy.** Do not include personal data or credentials in your answer.

## Format of the answer

1. **Decision table:** for each candidate, value, cost (hours or days and the files touched), risk, dependencies, level of evidence (VERIFIED/INFERRED/UNKNOWN) and a **verdict** (do now, defer, drop).
2. **Recommended order of execution**, with the reasoning.
3. **For each "do now" item:** a design sketch, a **measurable** acceptance criterion and how to measure it.
4. **Weaknesses in the earlier analysis** (every one you find, with evidence; none invented to fill a quota) and what changed in the conclusions because of them.
5. **New items** you would add.
6. **What you could not determine**, and what would be needed to find out.

Be specific, cite `file:line` or a URL for every factual claim, and be brief where there is nothing to discuss.
