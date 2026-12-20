// Opens the "Webcam Android" system camera through Media Foundation, the way an app would, and reads
// frames for N seconds. It exercises the whole path (phone, decoder, source DLL, Frame Server, reader).
//
//   camera-client.exe [seconds] [--save picture.bmp]
//
// --save writes the last frame it read as a 24-bit BMP (NV12 converted with BT.601 limited range, for a
// quick look at what an application would receive; it is not a colour-accurate reference).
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
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

using Microsoft::WRL::ComPtr;

constexpr DWORD kFirstVideoStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
using Clock = std::chrono::steady_clock;

uint8_t clampByte(int value) { return static_cast<uint8_t>(std::clamp(value, 0, 255)); }

// NV12 (tightly packed: width*height luma, then interleaved UV at half resolution) to a bottom-up BMP.
bool saveBmp(const wchar_t* path, const uint8_t* nv12, size_t size, unsigned width, unsigned height) {
    if (size < static_cast<size_t>(width) * height * 3 / 2) return false;
    const size_t rowBytes = (static_cast<size_t>(width) * 3 + 3) & ~static_cast<size_t>(3);
    std::vector<uint8_t> pixels(rowBytes * height);
    const uint8_t* chroma = nv12 + static_cast<size_t>(width) * height;
    for (unsigned y = 0; y < height; ++y) {
        uint8_t* row = &pixels[rowBytes * (height - 1 - y)];
        for (unsigned x = 0; x < width; ++x) {
            const int luma = 298 * (nv12[static_cast<size_t>(y) * width + x] - 16);
            const size_t c = static_cast<size_t>(y / 2) * width + (x / 2) * 2;
            const int u = chroma[c] - 128, v = chroma[c + 1] - 128;
            row[x * 3 + 0] = clampByte((luma + 516 * u + 128) >> 8);
            row[x * 3 + 1] = clampByte((luma - 100 * u - 208 * v + 128) >> 8);
            row[x * 3 + 2] = clampByte((luma + 409 * v + 128) >> 8);
        }
    }
    uint8_t header[54]{};
    const uint32_t fileSize = static_cast<uint32_t>(sizeof(header) + pixels.size());
    header[0] = 0x42; header[1] = 0x4D;
    std::memcpy(header + 2, &fileSize, 4);
    const uint32_t offset = sizeof(header), info = 40;
    const uint16_t planes = 1, bits = 24;
    std::memcpy(header + 10, &offset, 4);
    std::memcpy(header + 14, &info, 4);
    std::memcpy(header + 18, &width, 4);
    std::memcpy(header + 22, &height, 4);
    std::memcpy(header + 26, &planes, 2);
    std::memcpy(header + 28, &bits, 2);
    FILE* file = nullptr;
    if (_wfopen_s(&file, path, L"wb") != 0 || !file) return false;
    const bool ok = std::fwrite(header, 1, sizeof(header), file) == sizeof(header) &&
                    std::fwrite(pixels.data(), 1, pixels.size(), file) == pixels.size();
    std::fclose(file);
    return ok;
}

double percentile(std::vector<double> values, double fraction) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    return values[static_cast<size_t>(fraction * static_cast<double>(values.size() - 1))];
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    int seconds = 30;
    const wchar_t* savePath = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (std::wcscmp(argv[i], L"--save") == 0 && i + 1 < argc) savePath = argv[++i];
        else seconds = _wtoi(argv[i]);
    }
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
    ComPtr<IMFSample> lastSample;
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
        if (savePath) lastSample = sample;
        ++frames;
    }
    const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    std::printf("frames=%u in %.1fs -> %.1f fps\n", frames, elapsed, frames / elapsed);
    std::printf("gap ms: p50=%.1f p95=%.1f p99=%.1f max=%.1f\n", percentile(gaps, .5), percentile(gaps, .95),
                percentile(gaps, .99), percentile(gaps, 1));
    std::printf("sample age on arrival ms: p50=%.1f p95=%.1f max=%.1f\n", percentile(ages, .5), percentile(ages, .95),
                percentile(ages, 1));
    if (savePath) {
        bool saved = false;
        ComPtr<IMFMediaBuffer> buffer;
        if (lastSample && SUCCEEDED(lastSample->ConvertToContiguousBuffer(&buffer))) {
            BYTE* bytes = nullptr;
            DWORD length = 0;
            if (SUCCEEDED(buffer->Lock(&bytes, nullptr, &length))) {
                saved = saveBmp(savePath, bytes, length, width, height);
                buffer->Unlock();
            }
        }
        std::wprintf(L"%s %s\n", saved ? L"saved" : L"could not save", savePath);
    }
    std::printf("stream clock span %.2fs\n", static_cast<double>(lastStamp - firstStamp) / 1e7);
    source->Shutdown();
    MFShutdown();
    return frames > 0 ? 0 : 1;
}
