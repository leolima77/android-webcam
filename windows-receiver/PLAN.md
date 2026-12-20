# Windows receiver

The phone works as a system webcam over USB, with a C++ receiver and Media Foundation. The same WCM1 protocol from Android serves both Windows versions.

| First target | Camera registration | Deployment prerequisite |
|---|---|---|
| Windows 10 22H2 x64, build 19045 | Camera Frame Server Custom Media Source with its own PnP device, a UMDF stub and an INF that ties the camera interface to the source's CLSID | Signed driver package and installation with administrative privileges |
| Windows 11 x64, build 22000 or later | `MFCreateVirtualCamera` with a software source, system lifetime and access for all users | Machine-wide registration of the COM source and installation with administrative privileges |

Build 19045 and x64 are the initial validation scope. Support for earlier Windows 10 builds and other architectures depends on its own validation. The Windows 11 path uses the registration described in the table above. OBS can be used as a test client.

## Architecture

```text
Android -> adb forward -> WCM1/TCP -> Media Foundation H.264 decoder
                                            |-> Win32 preview
                                            +-> COM source -> Camera Frame Server -> applications
```

The receiver and the COM source share the transport and decoding code. The DLL provides `IMFMediaSource`, `IMFMediaSourceEx`, `IMFMediaStream`, events and `IKsControl`, as the Frame Server contract requires. The common binaries must load on build 19045. The call that exists only on Windows 11 stays in that version's registration utility.

Android allows one TCP client at a time. While the webcam is in use, the COM source holds the connection, and the preview should use the registered camera if it is opened at the same time. The DLL runs inside the Frame Server, in Session 0 as Local Service. adb and any user interaction stay outside the DLL. Validate loopback from the service's session with the forward set up by adb.

Start the lab camera with a fixed NV12 format. The source must advertise formats even when the phone is disconnected. Later, keep the format negotiated by the application when the resolution or fps changes on Android. Test conversion and output cadence before promising 4K or offering YUY2 to clients that need it.

## Phases and criteria

0. **Environment.** Confirm build, architecture, free space, adb, the USB device, the forward and the `WCM1` handshake, MSVC and the SDK. The WDK is needed for the Windows 10 prototype. Ask before downloading large components, and report what was found before moving on.
1. **Common receiver.** Build and test first with a synthetic H.264 source and then with the phone. Check resolution, fps, disconnection and format changes with the preview.
2. **COM source feasibility.** Use [SimpleMediaSource](https://learn.microsoft.com/en-us/samples/microsoft/windows-driver-samples/simplemediasource-sample/) as the reference and prove enumeration, opening and synthetic capture on build 19045. The [repository INF](https://raw.githubusercontent.com/microsoft/Windows-driver-samples/main/general/SimpleMediaSource/SimpleMediaSourceDriver/SimpleMediaSourceDriver.inf) declares a minimum of 17134. The INF published in the [Frame Server article](https://learn.microsoft.com/en-us/windows-hardware/drivers/stream/frame-server-custom-media-source) declares a minimum of 25326. Use the first as the reference and check the versions and the installation tools on the host. Any signing decision must be authorized before deployment.
3. **Camera with Android video.** Integrate the same source with PnP/UMDF on Windows 10 and with `MFCreateVirtualCamera` on Windows 11. Confirm the service activates the CLSID and record the method observed on each version. Validate the Camera app, a browser, Teams and Zoom on both versions, including the image received by the other participant of a call. Test startup without a phone, reconnection, suspend and removal.
4. **Installation and distribution.** Create `install.ps1` and `uninstall.ps1` with elevation and rollback. On Windows 10, register and remove only the product's device, package and components. On Windows 11, register the DLL and create/remove the camera through the API. Plan HLK/WHCP for the Windows 10 distribution package and confirm the applicable submission before counting on public distribution.

Deployment references: [WDK for Visual Studio 2022](https://learn.microsoft.com/en-us/windows-hardware/drivers/other-wdk-downloads), [virtual camera API](https://learn.microsoft.com/en-us/windows/win32/api/mfvirtualcamera/nf-mfvirtualcamera-mfcreatevirtualcamera), [signing options](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/driver-signing-offerings) and [WHCP for Windows 10 22H2](https://techcommunity.microsoft.com/blog/windows-hardware-certification/whcp-guidance-for-windows-10-version-22h2/3586362).
