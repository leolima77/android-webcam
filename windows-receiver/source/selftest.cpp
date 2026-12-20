// Loads webcam-source.dll in-process (no registration) and checks the synthetic stream contract.
#include "camera_source.hpp"

#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <propidl.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

using Microsoft::WRL::ComPtr;
using GetClassObjectFn = HRESULT(__stdcall*)(REFCLSID, REFIID, void**);
using namespace std::chrono_literals;

namespace {

void check(HRESULT result, const char* operation) {
    if (SUCCEEDED(result)) return;
    char code[64]{};
    std::snprintf(code, sizeof(code), " (0x%08lX)", static_cast<unsigned long>(result));
    throw std::runtime_error(std::string(operation) + " failed" + code);
}

void run(const char* path, const char* dumpPath) {
    HMODULE module = LoadLibraryA(path);
    if (!module) throw std::runtime_error("LoadLibrary failed for " + std::string(path));
    auto getClassObject = reinterpret_cast<GetClassObjectFn>(GetProcAddress(module, "DllGetClassObject"));
    if (!getClassObject) throw std::runtime_error("DllGetClassObject not exported");

    ComPtr<IClassFactory> factory;
    check(getClassObject(webcam::source::kSourceClsid, IID_PPV_ARGS(&factory)), "DllGetClassObject");
    // Windows 11 path: the Frame Server asks for IMFActivate, then activates the source.
    ComPtr<IMFActivate> activate;
    check(factory->CreateInstance(nullptr, IID_PPV_ARGS(&activate)), "CreateInstance(IMFActivate)");
    ComPtr<IMFMediaSource> source;
    check(activate->ActivateObject(IID_PPV_ARGS(&source)), "ActivateObject");
    std::puts("IMFActivate path: OK");

    ComPtr<IMFPresentationDescriptor> presentation;
    check(source->CreatePresentationDescriptor(&presentation), "CreatePresentationDescriptor");
    BOOL selected = FALSE;
    ComPtr<IMFStreamDescriptor> streamDescriptor;
    check(presentation->GetStreamDescriptorByIndex(0, &selected, &streamDescriptor), "GetStreamDescriptorByIndex");
    ComPtr<IMFMediaTypeHandler> handler;
    check(streamDescriptor->GetMediaTypeHandler(&handler), "GetMediaTypeHandler");
    ComPtr<IMFMediaType> type;
    check(handler->GetCurrentMediaType(&type), "GetCurrentMediaType");
    GUID subtype{};
    UINT32 width = 0, height = 0, numerator = 0, denominator = 1;
    check(type->GetGUID(MF_MT_SUBTYPE, &subtype), "Subtype");
    check(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height), "Frame size");
    check(MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &numerator, &denominator), "Frame rate");
    std::printf("Media type: %s %ux%u %u/%u fps, selected=%d\n",
                subtype == MFVideoFormat_NV12 ? "NV12" : "other", width, height, numerator, denominator, selected);
    if (subtype != MFVideoFormat_NV12 || width != webcam::source::kWidth || height != webcam::source::kHeight) {
        throw std::runtime_error("Unexpected media type");
    }

    check(source->Start(presentation.Get(), nullptr, nullptr), "Start");

    ComPtr<IMFMediaStream> stream;
    for (bool started = false; !started;) {
        ComPtr<IMFMediaEvent> event;
        check(source->GetEvent(0, &event), "Source GetEvent");
        MediaEventType eventType{};
        check(event->GetType(&eventType), "GetType");
        if (eventType == MENewStream) {
            PROPVARIANT value;
            PropVariantInit(&value);
            check(event->GetValue(&value), "MENewStream value");
            if (value.vt == VT_UNKNOWN) check(value.punkVal->QueryInterface(IID_PPV_ARGS(&stream)), "Stream QI");
            PropVariantClear(&value);
        } else if (eventType == MESourceStarted) {
            started = true;
        }
    }
    if (!stream) throw std::runtime_error("No stream announced");
    std::printf("Source started, stream announced\n");

    constexpr unsigned wanted = 60;
    for (unsigned i = 0; i < wanted; ++i) check(stream->RequestSample(nullptr), "RequestSample");

    unsigned samples = 0;
    LONGLONG first = -1, last = 0;
    bool monotonic = true;
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (samples < wanted) {
        ComPtr<IMFMediaEvent> event;
        const HRESULT hr = stream->GetEvent(MF_EVENT_FLAG_NO_WAIT, &event);
        if (hr == MF_E_NO_EVENTS_AVAILABLE) {
            if (std::chrono::steady_clock::now() > deadline) {
                throw std::runtime_error("Timed out after " + std::to_string(samples) + " samples");
            }
            Sleep(5);
            continue;
        }
        check(hr, "Stream GetEvent");
        MediaEventType eventType{};
        check(event->GetType(&eventType), "GetType");
        if (eventType != MEMediaSample) continue;

        PROPVARIANT value;
        PropVariantInit(&value);
        check(event->GetValue(&value), "Sample value");
        ComPtr<IMFSample> sample;
        const HRESULT castResult = value.vt == VT_UNKNOWN
            ? value.punkVal->QueryInterface(IID_PPV_ARGS(&sample))
            : E_FAIL;
        PropVariantClear(&value);
        check(castResult, "Sample QI");

        LONGLONG time = 0;
        check(sample->GetSampleTime(&time), "GetSampleTime");
        ComPtr<IMFMediaBuffer> buffer;
        check(sample->GetBufferByIndex(0, &buffer), "GetBufferByIndex");
        DWORD length = 0;
        check(buffer->GetCurrentLength(&length), "GetCurrentLength");
        if (length != webcam::source::kWidth * webcam::source::kHeight * 3 / 2) {
            throw std::runtime_error("Unexpected sample length " + std::to_string(length));
        }
        if (samples == wanted - 1 && dumpPath) {
            BYTE* data = nullptr;
            DWORD maxLength = 0;
            check(buffer->Lock(&data, &maxLength, nullptr), "Lock first sample");
            FILE* file = nullptr;
            if (fopen_s(&file, dumpPath, "wb") == 0 && file) {
                std::fwrite(data, 1, webcam::source::kWidth * webcam::source::kHeight, file);  // luma plane
                std::fclose(file);
            }
            buffer->Unlock();
            std::printf("Dumped luma plane of first sample to %s\n", dumpPath);
        }
        if (first < 0) first = time;
        else if (time <= last) monotonic = false;
        last = time;
        ++samples;
    }

    const double fps = samples > 1 ? (samples - 1) * 1e7 / static_cast<double>(last - first) : 0.0;
    std::printf("Samples: %u, timestamps monotonic: %s, measured %.2f fps\n",
                samples, monotonic ? "yes" : "no", fps);
    if (!monotonic) throw std::runtime_error("Timestamps are not monotonic");

    // Second client on a source that is still active. When the Camera app closes, the Frame Server only
    // sets the stream to STOPPED; when an app opens the camera again it calls Start on the same source.
    // The source must answer with MEUpdatedStream, a new MEStreamStarted and MESourceStarted, and
    // sample requests must work again. Without this the Frame Server waits about 20 s and then crashes.
    {
        ComPtr<IMFMediaStream2> stream2;
        check(stream.As(&stream2), "IMFMediaStream2 QI");
        check(stream2->SetStreamState(MF_STREAM_STATE_STOPPED), "SetStreamState(STOPPED)");
        check(source->Start(presentation.Get(), nullptr, nullptr), "Start (second client)");

        bool updated = false, newStream = false, sourceStarted = false;
        const auto sourceDeadline = std::chrono::steady_clock::now() + 5s;
        while (!sourceStarted) {
            if (std::chrono::steady_clock::now() > sourceDeadline) throw std::runtime_error("Second Start: no MESourceStarted");
            ComPtr<IMFMediaEvent> event;
            const HRESULT hr = source->GetEvent(MF_EVENT_FLAG_NO_WAIT, &event);
            if (hr == MF_E_NO_EVENTS_AVAILABLE) { Sleep(5); continue; }
            check(hr, "Source GetEvent (second Start)");
            MediaEventType eventType{};
            check(event->GetType(&eventType), "GetType");
            if (eventType == MEUpdatedStream) updated = true;
            else if (eventType == MENewStream) newStream = true;
            else if (eventType == MESourceStarted) sourceStarted = true;
        }
        if (newStream || !updated) throw std::runtime_error("Second Start must announce the stream with MEUpdatedStream");

        bool streamStarted = false;
        unsigned again = 0;
        const unsigned wantedAgain = 15;
        for (unsigned i = 0; i < wantedAgain; ++i) check(stream->RequestSample(nullptr), "RequestSample (second client)");
        const auto streamDeadline = std::chrono::steady_clock::now() + 10s;
        while (!streamStarted || again < wantedAgain) {
            if (std::chrono::steady_clock::now() > streamDeadline) {
                throw std::runtime_error("Second Start: streamStarted=" + std::to_string(streamStarted) +
                                         " samples=" + std::to_string(again));
            }
            ComPtr<IMFMediaEvent> event;
            const HRESULT hr = stream->GetEvent(MF_EVENT_FLAG_NO_WAIT, &event);
            if (hr == MF_E_NO_EVENTS_AVAILABLE) { Sleep(5); continue; }
            check(hr, "Stream GetEvent (second Start)");
            MediaEventType eventType{};
            check(event->GetType(&eventType), "GetType");
            if (eventType == MEStreamStarted) streamStarted = true;
            else if (eventType == MEMediaSample) ++again;
        }
        std::printf("Second Start on an active source: MEUpdatedStream, MEStreamStarted and %u samples\n", again);
    }

    check(source->Stop(), "Stop");
    check(source->Shutdown(), "Shutdown");
    stream.Reset();
    source.Reset();
    factory.Reset();
}

}  // namespace

int main(int argc, char** argv) {
    const char* path = argc > 1 ? argv[1] : "webcam-source.dll";
    const char* dumpPath = argc > 2 ? argv[2] : nullptr;
    try {
        check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "CoInitializeEx");
        check(MFStartup(MF_VERSION), "MFStartup");
        run(path, dumpPath);
        MFShutdown();
        CoUninitialize();
        std::printf("PASS\n");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        MFShutdown();
        CoUninitialize();
        return 1;
    }
}
