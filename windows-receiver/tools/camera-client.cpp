// Opens the "Webcam Android" system camera through Media Foundation, the way an app would, and reads
// frames for N seconds. It exercises the whole path (phone, decoder, source DLL, Frame Server, reader).
//
//   camera-client.exe [seconds]
//
// Reports the delivery rate, the gap between consecutive frames (the pacing/judder) and the age of each
// sample when it reaches the client (the source stamps a sample with the system clock when it builds it,
// so the age is the time the Frame Server and the reader held it). To also get the Frame Server's CPU use,
// sample the FrameServer service's process while this runs.
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

using Microsoft::WRL::ComPtr;

constexpr DWORD kFirstVideoStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
using Clock = std::chrono::steady_clock;

double percentile(std::vector<double> values, double fraction) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    return values[static_cast<size_t>(fraction * static_cast<double>(values.size() - 1))];
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const int seconds = argc > 1 ? _wtoi(argv[1]) : 30;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION);

    ComPtr<IMFAttributes> query;
    MFCreateAttributes(&query, 1);
    query->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    MFEnumDeviceSources(query.Get(), &devices, &count);
    ComPtr<IMFActivate> chosen;
    for (UINT32 i = 0; i < count; ++i) {
        WCHAR* name = nullptr;
        UINT32 length = 0;
        devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &length);
        std::wprintf(L"device %u: %s\n", i, name ? name : L"?");
        if (name && std::wstring(name).find(L"Webcam Android") != std::wstring::npos) chosen = devices[i];
        CoTaskMemFree(name);
    }
    for (UINT32 i = 0; i < count; ++i) devices[i]->Release();
    CoTaskMemFree(devices);
    if (!chosen) {
        std::puts("The 'Webcam Android' camera was not found. Is it installed (install-win11.ps1)?");
        return 2;
    }

    ComPtr<IMFMediaSource> source;
    HRESULT hr = chosen->ActivateObject(IID_PPV_ARGS(&source));
    if (FAILED(hr)) {
        std::printf("ActivateObject failed 0x%08lX\n", static_cast<unsigned long>(hr));
        return 3;
    }
    ComPtr<IMFSourceReader> reader;
    hr = MFCreateSourceReaderFromMediaSource(source.Get(), nullptr, &reader);
    if (FAILED(hr)) {
        std::printf("MFCreateSourceReaderFromMediaSource failed 0x%08lX\n", static_cast<unsigned long>(hr));
        return 4;
    }
    ComPtr<IMFMediaType> type;
    reader->GetCurrentMediaType(kFirstVideoStream, &type);
    UINT32 width = 0, height = 0;
    MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height);
    std::printf("negotiated %ux%u\n", width, height);

    std::vector<double> gaps, ages;
    unsigned frames = 0;
    const auto start = Clock::now();
    auto last = start;
    LONGLONG firstStamp = -1, lastStamp = 0;
    while (std::chrono::duration<double>(Clock::now() - start).count() < seconds) {
        DWORD flags = 0;
        LONGLONG stamp = 0;
        ComPtr<IMFSample> sample;
        hr = reader->ReadSample(kFirstVideoStream, 0, nullptr, &flags, &stamp, &sample);
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR)) {
            std::printf("read error 0x%08lX flags=0x%lX\n", static_cast<unsigned long>(hr), flags);
            break;
        }
        if (!sample) continue;
        const auto now = Clock::now();
        if (frames) gaps.push_back(std::chrono::duration<double, std::milli>(now - last).count());
        last = now;
        ages.push_back(static_cast<double>(MFGetSystemTime() - stamp) / 10000.0);
        if (firstStamp < 0) firstStamp = stamp;
        lastStamp = stamp;
        ++frames;
    }
    const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    std::printf("frames=%u in %.1fs -> %.1f fps\n", frames, elapsed, frames / elapsed);
    std::printf("gap ms: p50=%.1f p95=%.1f p99=%.1f max=%.1f\n", percentile(gaps, .5), percentile(gaps, .95),
                percentile(gaps, .99), percentile(gaps, 1));
    std::printf("sample age on arrival ms: p50=%.1f p95=%.1f max=%.1f\n", percentile(ages, .5), percentile(ages, .95),
                percentile(ages, 1));
    std::printf("stream clock span %.2fs\n", static_cast<double>(lastStamp - firstStamp) / 1e7);
    source->Shutdown();
    MFShutdown();
    return frames > 0 ? 0 : 1;
}
