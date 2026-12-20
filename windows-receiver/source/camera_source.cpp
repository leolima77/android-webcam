#include "camera_source.hpp"
#include "../receiver.hpp"

#include <windows.h>
#include <propidl.h>
#include <unknwn.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <ks.h>
#include <ksproxy.h>
#include <ksmedia.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <stop_token>
#include <thread>
#include <vector>

namespace webcam::source {
namespace {

using Microsoft::WRL::ComPtr;
using namespace std::chrono;
using namespace std::chrono_literals;

#define RETURN_IF_FAILED(expression)                 \
    do {                                             \
        const HRESULT hr_ = (expression);            \
        if (FAILED(hr_)) return hr_;                 \
    } while (false)

constexpr uint16_t phonePort = 9000;
constexpr DWORD frameBytes = kWidth * kHeight * 3 / 2;
constexpr LONGLONG frameDuration = 10'000'000LL / kFps;  // 100 ns units
std::atomic<long> liveObjects{0};

// Diagnostic trace, switched on at run time with no rebuild and no admin rights: create the file
// C:\Users\Public\awebcam-trace.enable and the DLL logs to C:\Users\Public\awebcam-trace.log (services
// can write there); delete the enable file to stop. The enable file is checked once per second and the
// log is rotated at 8 MB.
bool traceEnabled() {
    static std::atomic<ULONGLONG> nextCheck{0};
    static std::atomic<bool> enabled{false};
    const ULONGLONG now = GetTickCount64();
    if (now >= nextCheck.load()) {
        enabled = GetFileAttributesW(L"C:\\Users\\Public\\awebcam-trace.enable") != INVALID_FILE_ATTRIBUTES;
        nextCheck = now + 1000;
    }
    return enabled;
}

void trace(const char* what, const GUID* a = nullptr, const GUID* b = nullptr, long value = 0) {
    if (!traceEnabled()) return;
    static std::mutex traceMutex;
    std::lock_guard lock(traceMutex);
    constexpr const char* path = "C:\\Users\\Public\\awebcam-trace.log";
    FILE* file = nullptr;
    if (fopen_s(&file, path, "a") != 0 || !file) return;
    if (_ftelli64(file) > 8LL * 1024 * 1024) {
        fclose(file);
        MoveFileExA(path, "C:\\Users\\Public\\awebcam-trace.old.log", MOVEFILE_REPLACE_EXISTING);
        if (fopen_s(&file, path, "a") != 0 || !file) return;
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    char first[64] = "", second[64] = "";
    auto format = [](const GUID* g, char* out) {
        if (g) sprintf_s(out, 64, "{%08lX-%04hX-%04hX-%02X%02X-%02X%02X%02X%02X%02X%02X}", g->Data1, g->Data2, g->Data3,
                         g->Data4[0], g->Data4[1], g->Data4[2], g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6], g->Data4[7]);
    };
    format(a, first);
    format(b, second);
    fprintf(file, "%02d:%02d:%02d.%03d pid=%lu tid=%lu %s %s %s %ld\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds,
            GetCurrentProcessId(), GetCurrentThreadId(), what, first, second, value);
    fclose(file);
}

void trace(const std::string& text) { trace(text.c_str()); }

// True the first time each key is seen: keeps repetitive calls (QueryInterface, KsProperty) out of the log.
bool firstTime(const std::string& key) {
    static std::mutex seenMutex;
    static std::set<std::string> seen;
    std::lock_guard lock(seenMutex);
    return seen.insert(key).second;
}

std::string guidText(const GUID& g) {
    char text[64];
    sprintf_s(text, "{%08lX-%04hX-%04hX-%02X%02X-%02X%02X%02X%02X%02X%02X}", g.Data1, g.Data2, g.Data3, g.Data4[0],
              g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return text;
}

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

// Sleeps until a time point with sub-millisecond accuracy. std::this_thread::sleep_until follows the
// system timer, which ticks every ~15.6 ms by default: a 33 ms frame period then comes out as 31 or
// 47 ms and the video judders even though the average is 30 fps. A high-resolution waitable timer
// (Windows 10 1803+) does not have that problem; where it is unavailable this falls back to sleep_until.
class PacingTimer {
public:
    PacingTimer() { timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS); }
    ~PacingTimer() { if (timer_) CloseHandle(timer_); }
    PacingTimer(const PacingTimer&) = delete;
    PacingTimer& operator=(const PacingTimer&) = delete;

    void sleepUntil(steady_clock::time_point when) {
        const auto remaining = when - steady_clock::now();
        if (remaining <= steady_clock::duration::zero()) return;
        if (timer_) {
            LARGE_INTEGER due;
            due.QuadPart = -duration_cast<nanoseconds>(remaining).count() / 100;  // negative = relative, 100 ns units
            if (SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE)) {
                WaitForSingleObject(timer_, INFINITE);
                return;
            }
        }
        std::this_thread::sleep_until(when);
    }

    bool highResolution() const { return timer_ != nullptr; }

private:
    HANDLE timer_ = nullptr;
};

using Nv12Buffer = std::vector<uint8_t>;

HRESULT makeNv12Type(IMFMediaType** result) {
    ComPtr<IMFMediaType> type;
    RETURN_IF_FAILED(MFCreateMediaType(&type));
    RETURN_IF_FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
    RETURN_IF_FAILED(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12));
    RETURN_IF_FAILED(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, kWidth, kHeight));
    RETURN_IF_FAILED(MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, kFps, 1));
    RETURN_IF_FAILED(MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_SAMPLE_SIZE, frameBytes));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_DEFAULT_STRIDE, kWidth));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709));
    *result = type.Detach();
    return S_OK;
}

// Placeholder shown while no phone is connected: a moving diagonal gradient, neutral chroma.
void fillPlaceholder(uint8_t* data, uint64_t index) {
    const auto shift = static_cast<unsigned>(index * 4);
    for (unsigned y = 0; y < kHeight; ++y) {
        uint8_t* row = data + static_cast<size_t>(y) * kWidth;
        for (unsigned x = 0; x < kWidth; ++x) row[x] = static_cast<uint8_t>(x + y + shift);
    }
    std::memset(data + static_cast<size_t>(kWidth) * kHeight, 128, static_cast<size_t>(kWidth) * kHeight / 2);
}

// Letterboxes a phone frame of any size into the fixed 1280x720 NV12 canvas, keeping its aspect ratio.
// Nearest-neighbour sampling; range and matrix flags are not converted yet.
Nv12Buffer toCanvas(const webcam::Nv12Frame& frame) {
    Nv12Buffer canvas(frameBytes);
    uint8_t* luma = canvas.data();
    uint8_t* chroma = luma + static_cast<size_t>(kWidth) * kHeight;
    std::memset(luma, 16, static_cast<size_t>(kWidth) * kHeight);
    std::memset(chroma, 128, static_cast<size_t>(kWidth) * kHeight / 2);

    const double scale = std::min(static_cast<double>(kWidth) / frame.width,
                                  static_cast<double>(kHeight) / frame.height);
    const unsigned drawWidth = std::min(kWidth, static_cast<unsigned>(frame.width * scale)) & ~1u;
    const unsigned drawHeight = std::min(kHeight, static_cast<unsigned>(frame.height * scale)) & ~1u;
    if (!drawWidth || !drawHeight) return canvas;
    const unsigned originX = ((kWidth - drawWidth) / 2) & ~1u;
    const unsigned originY = ((kHeight - drawHeight) / 2) & ~1u;

    // Source column for every output column, computed once instead of a division per pixel.
    std::vector<unsigned> lumaColumn(drawWidth);
    for (unsigned dx = 0; dx < drawWidth; ++dx) lumaColumn[dx] = static_cast<unsigned>(static_cast<size_t>(dx) * frame.width / drawWidth);
    std::vector<unsigned> chromaColumn(drawWidth / 2);
    for (unsigned cx = 0; cx < drawWidth / 2; ++cx) chromaColumn[cx] = (2 * cx * frame.width / drawWidth) & ~1u;

    for (unsigned dy = 0; dy < drawHeight; ++dy) {
        const unsigned sy = dy * frame.height / drawHeight;
        const uint8_t* source = frame.luma + static_cast<size_t>(sy) * frame.stride;
        uint8_t* target = luma + static_cast<size_t>(originY + dy) * kWidth + originX;
        for (unsigned dx = 0; dx < drawWidth; ++dx) target[dx] = source[lumaColumn[dx]];
    }
    for (unsigned cy = 0; cy < drawHeight / 2; ++cy) {
        const unsigned sy = (2 * cy) * frame.height / drawHeight;
        const uint8_t* source = frame.chroma + static_cast<size_t>(sy / 2) * frame.stride;
        uint8_t* target = chroma + static_cast<size_t>(originY / 2 + cy) * kWidth + originX;
        for (unsigned cx = 0; cx < drawWidth / 2; ++cx) {
            const unsigned sx = chromaColumn[cx];
            target[2 * cx] = source[sx];
            target[2 * cx + 1] = source[sx + 1];
        }
    }
    return canvas;
}

// Builds one NV12 sample: the phone frame when available, otherwise the placeholder.
ComPtr<IMFSample> makeSample(uint64_t index, const Nv12Buffer* phoneFrame) {
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(frameBytes, &buffer))) return {};
    BYTE* data = nullptr;
    DWORD maxLength = 0;
    if (FAILED(buffer->Lock(&data, &maxLength, nullptr))) return {};
    if (phoneFrame) std::memcpy(data, phoneFrame->data(), frameBytes);
    else fillPlaceholder(data, index);
    buffer->Unlock();
    buffer->SetCurrentLength(frameBytes);

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample))) return {};
    sample->AddBuffer(buffer.Get());
    // Virtual-camera samples are stamped on the system clock (as in Microsoft's SimpleMediaSource).
    const LONGLONG now = MFGetSystemTime();
    sample->SetSampleTime(now);
    sample->SetSampleDuration(frameDuration);
    sample->SetUINT64(MFSampleExtension_DeviceTimestamp, static_cast<UINT64>(now));
    sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
    return sample;
}

class CameraSource;

// Produces frames only while the Frame Server has outstanding RequestSample tokens.
// Frames are real-time paced: when no token is waiting, the frame slot is skipped.
class CameraStream final : public IMFMediaStream2 {
public:
    CameraStream(CameraSource* owner, IMFStreamDescriptor* descriptor, IMFMediaEventQueue* events)
        : owner_(owner), descriptor_(descriptor), events_(events) {}

    ~CameraStream() { halt(); }

    STDMETHODIMP QueryInterface(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaEventGenerator) ||
            riid == __uuidof(IMFMediaStream) || riid == __uuidof(IMFMediaStream2)) {
            *object = static_cast<IMFMediaStream2*>(this);
            AddRef();
            return S_OK;
        }
        if (firstTime(std::string("Stream.QI") + guidText(riid))) trace("Stream.QI unsupported", &riid);
        *object = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG count = --refs_;
        if (count == 0) delete this;
        return count;
    }

    STDMETHODIMP GetEvent(DWORD flags, IMFMediaEvent** event) override {
        return events_->GetEvent(flags, event);
    }
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state) override {
        return events_->BeginGetEvent(callback, state);
    }
    STDMETHODIMP EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event) override {
        return events_->EndGetEvent(result, event);
    }
    STDMETHODIMP QueueEvent(MediaEventType type, REFGUID extended, HRESULT status,
                            const PROPVARIANT* value) override {
        return events_->QueueEventParamVar(type, extended, status, value);
    }

    STDMETHODIMP GetMediaSource(IMFMediaSource** source) override;

    STDMETHODIMP GetStreamDescriptor(IMFStreamDescriptor** descriptor) override {
        if (!descriptor) return E_POINTER;
        std::lock_guard lock(mutex_);
        if (!owner_) return MF_E_SHUTDOWN;
        *descriptor = descriptor_.Get();
        (*descriptor)->AddRef();
        return S_OK;
    }

    STDMETHODIMP RequestSample(IUnknown* token) override {
        std::lock_guard lock(mutex_);
        if (!owner_) return MF_E_SHUTDOWN;
        lastRequestTicks_.store(steady_clock::now().time_since_epoch().count());
        if (++requests_ % 300 == 1) trace("Stream.RequestSample count", nullptr, nullptr, static_cast<long>(requests_.load()));
        tokens_.emplace_back(token);
        return S_OK;
    }

    // IMFMediaStream2: the Frame Server drives virtual-camera streams through these.
    STDMETHODIMP SetStreamState(MF_STREAM_STATE state) override {
        std::lock_guard lock(mutex_);
        if (!owner_) return MF_E_SHUTDOWN;
        trace("Stream.SetStreamState", nullptr, nullptr, static_cast<long>(state));
        if (state != MF_STREAM_STATE_RUNNING) tokens_.clear();  // a stopped or paused stream owes no samples
        state_ = state;
        return S_OK;
    }
    STDMETHODIMP GetStreamState(MF_STREAM_STATE* state) override {
        if (!state) return E_POINTER;
        std::lock_guard lock(mutex_);
        if (!owner_) return MF_E_SHUTDOWN;
        *state = state_;
        return S_OK;
    }

    // Frame Server reads these to route the stream (category, shared mode, frame source type).
    void setAttributes(IMFAttributes* attributes) { attributes_ = attributes; }

    HRESULT copyAttributes(IMFAttributes** result) {
        std::lock_guard lock(mutex_);
        if (!owner_) return MF_E_SHUTDOWN;
        if (!attributes_) return E_UNEXPECTED;
        RETURN_IF_FAILED(MFCreateAttributes(result, 0));
        return attributes_->CopyAllItems(*result);
    }

    void start() {
        std::lock_guard lock(mutex_);
        if (!owner_) return;
        lastRequestTicks_.store(steady_clock::now().time_since_epoch().count());
        PROPVARIANT empty;
        PropVariantInit(&empty);
        if (running_) {
            // Start on a source that is still active: an app opened the camera again after the previous
            // one closed (the Frame Server only set the stream to STOPPED). The Frame Server waits for a
            // fresh MEStreamStarted and, if it never comes, crashes itself after about 20 seconds.
            tokens_.clear();  // requests made for the previous client are void
            trace("Stream.restart: announcing MEStreamStarted again");
            events_->QueueEventParamVar(MEStreamStarted, GUID_NULL, S_OK, &empty);
            return;
        }
        running_ = true;
        trace("Stream.start");
        events_->QueueEventParamVar(MEStreamStarted, GUID_NULL, S_OK, &empty);
        worker_ = std::jthread([this](std::stop_token stop) { run(stop); });
        phone_ = std::jthread([this](std::stop_token stop) { receivePhone(stop); });
    }

    void halt() {
        std::jthread worker;
        std::jthread phone;
        {
            std::lock_guard lock(mutex_);
            if (!running_) return;
            running_ = false;
            worker = std::move(worker_);
            phone = std::move(phone_);
            PROPVARIANT empty;
            PropVariantInit(&empty);
            events_->QueueEventParamVar(MEStreamStopped, GUID_NULL, S_OK, &empty);
        }
        const auto began = steady_clock::now();
        trace("Stream.halt begin");
        for (std::jthread* thread : {&worker, &phone}) {
            thread->request_stop();
            if (thread->joinable()) thread->join();
        }
        trace("Stream.halt end", nullptr, nullptr,
              static_cast<long>(duration_cast<milliseconds>(steady_clock::now() - began).count()));
    }

    void detach() {
        halt();
        std::lock_guard lock(mutex_);
        owner_ = nullptr;
        tokens_.clear();
    }

private:
    // The Frame Server keeps pulling frames only while some app uses the camera. The phone accepts one
    // client at a time, so the connection is held only while samples are being requested and released
    // after idleLimit without any request (another client, such as the preview, can then use the phone).
    bool demanded() const {
        const auto lastRequest = steady_clock::time_point(steady_clock::duration(lastRequestTicks_.load()));
        return steady_clock::now() - lastRequest < idleLimit;
    }

    // Keeps the latest phone frame (letterboxed) for the pacing thread. Reconnects every second.
    void receivePhone(std::stop_token stop) {
        webcam::ReceiveOptions options;
        options.log = [](const std::string& text) { trace("Phone: " + text); };
        bool idleLogged = false;
        std::string lastError;
        while (!stop.stop_requested()) {
            if (!demanded()) {
                if (!idleLogged) {
                    trace("Stream.idle: no sample requests, phone released");
                    idleLogged = true;
                    std::lock_guard lock(frameMutex_);
                    latest_.reset();
                }
                std::this_thread::sleep_for(200ms);
                continue;
            }
            if (idleLogged) trace("Stream.active again: reconnecting to the phone");
            idleLogged = false;
            try {
                webcam::receiveFrames(phonePort, stop, [this, stop](const webcam::Nv12Frame& frame) {
                    if (stop.stop_requested() || !demanded()) return false;
                    auto canvas = std::make_shared<Nv12Buffer>(toCanvas(frame));
                    std::lock_guard lock(frameMutex_);
                    latest_ = std::move(canvas);
                    ++phoneFrames_;
                    return true;
                }, options);
            } catch (const std::exception& error) {
                // No phone or a dropped link: fall back to the placeholder until the next attempt.
                if (lastError != error.what()) {
                    lastError = error.what();
                    trace("Phone: " + lastError);
                }
                std::lock_guard lock(frameMutex_);
                latest_.reset();
            }
            for (int i = 0; i < 10 && !stop.stop_requested() && demanded(); ++i) std::this_thread::sleep_for(100ms);
        }
    }

    void run(std::stop_token stop) {
        const auto period = nanoseconds(1'000'000'000LL / kFps);
        PacingTimer pacing;
        trace(pacing.highResolution() ? "Stream.pacing: high-resolution timer" : "Stream.pacing: system timer (coarse)");
        auto next = steady_clock::now();
        uint64_t index = 0;
        while (!stop.stop_requested()) {
            std::optional<ComPtr<IUnknown>> token;
            {
                std::lock_guard lock(mutex_);
                if (!tokens_.empty()) {
                    token.emplace(std::move(tokens_.front()));
                    tokens_.pop_front();
                }
            }
            if (token) {
                std::shared_ptr<const Nv12Buffer> phoneFrame;
                {
                    std::lock_guard lock(frameMutex_);
                    phoneFrame = latest_;
                }
                ComPtr<IMFSample> sample = makeSample(index, phoneFrame.get());
                if (sample.Get()) {
                    if (token->Get()) sample->SetUnknown(MFSampleExtension_Token, token->Get());
                    const HRESULT queued = events_->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, sample.Get());
                    if (index % 60 == 0 || FAILED(queued)) {
                        trace(phoneFrame ? "Stream.Sample phone" : "Stream.Sample placeholder", nullptr, nullptr,
                              static_cast<long>(queued));
                    }
                } else {
                    trace("Stream.makeSample failed");
                }
            }
            if (token) ++delivered_;
            if (index % 150 == 0) {
                size_t waiting = 0;
                {
                    std::lock_guard lock(mutex_);
                    waiting = tokens_.size();
                }
                trace("Stream.stats samples=" + std::to_string(delivered_) + " phoneFrames=" + std::to_string(phoneFrames_.load()) +
                      " tokensWaiting=" + std::to_string(waiting) + " requests=" + std::to_string(requests_.load()));
            }
            ++index;
            next += period;
            const auto now = steady_clock::now();
            if (next < now) next = now;
            pacing.sleepUntil(next);
        }
    }

    std::atomic<ULONG> refs_{1};
    std::mutex mutex_;
    CameraSource* owner_;
    ComPtr<IMFStreamDescriptor> descriptor_;
    ComPtr<IMFMediaEventQueue> events_;
    std::deque<ComPtr<IUnknown>> tokens_;
    ComPtr<IMFAttributes> attributes_;
    std::jthread worker_;
    std::jthread phone_;
    static constexpr auto idleLimit = 8s;
    std::atomic<long long> lastRequestTicks_{0};
    std::atomic<uint64_t> requests_{0};
    std::atomic<uint64_t> phoneFrames_{0};
    uint64_t delivered_ = 0;
    bool running_ = false;
    MF_STREAM_STATE state_ = MF_STREAM_STATE_STOPPED;
    std::mutex frameMutex_;
    std::shared_ptr<const Nv12Buffer> latest_;
};

class CameraSource final : public IMFMediaSourceEx, public IKsControl, public IMFGetService {
public:
    CameraSource() { liveObjects.fetch_add(1); }

    ~CameraSource() {
        if (!shut_) (void)Shutdown();
        liveObjects.fetch_sub(1);
    }

    // Source-level profile: the legacy 30 fps profile, as the Windows camera stack expects to see.
    HRESULT createSourceAttributes() {
        RETURN_IF_FAILED(MFCreateAttributes(&attributes_, 1));
        ComPtr<IMFSensorProfileCollection> profiles;
        RETURN_IF_FAILED(MFCreateSensorProfileCollection(&profiles));
        ComPtr<IMFSensorProfile> profile;
        constexpr DWORD streamId = 0;
        RETURN_IF_FAILED(MFCreateSensorProfile(KSCAMERAPROFILE_Legacy, 0, nullptr, &profile));
        RETURN_IF_FAILED(profile->AddProfileFilter(streamId, L"((RES==;FRT<=30,1;SUT==))"));
        RETURN_IF_FAILED(profiles->AddProfile(profile.Get()));
        RETURN_IF_FAILED(attributes_->SetUnknown(MF_DEVICEMFT_SENSORPROFILE_COLLECTION, profiles.Get()));
        return S_OK;
    }

    HRESULT initialize() {
        RETURN_IF_FAILED(MFCreateEventQueue(&events_));
        RETURN_IF_FAILED(createSourceAttributes());
        ComPtr<IMFMediaType> type;
        RETURN_IF_FAILED(makeNv12Type(&type));
        IMFMediaType* types[] = {type.Get()};
        RETURN_IF_FAILED(MFCreateStreamDescriptor(0, 1, types, &descriptor_));
        ComPtr<IMFMediaTypeHandler> handler;
        RETURN_IF_FAILED(descriptor_->GetMediaTypeHandler(&handler));
        RETURN_IF_FAILED(handler->SetCurrentMediaType(type.Get()));
        ComPtr<IMFMediaEventQueue> streamEvents;
        RETURN_IF_FAILED(MFCreateEventQueue(&streamEvents));
        stream_.Attach(new CameraStream(this, descriptor_.Get(), streamEvents.Get()));
        ComPtr<IMFAttributes> streamAttributes;
        RETURN_IF_FAILED(MFCreateAttributes(&streamAttributes, 4));
        RETURN_IF_FAILED(streamAttributes->SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, PINNAME_VIDEO_CAPTURE));
        RETURN_IF_FAILED(streamAttributes->SetUINT32(MF_DEVICESTREAM_STREAM_ID, 0));
        RETURN_IF_FAILED(streamAttributes->SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, 1));
        RETURN_IF_FAILED(streamAttributes->SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES,
                                                     static_cast<UINT32>(MFFrameSourceTypes_Color)));
        stream_->setAttributes(streamAttributes.Get());
        return S_OK;
    }

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaSource) ||
            riid == __uuidof(IMFMediaSourceEx) || riid == __uuidof(IMFMediaEventGenerator)) {
            *object = static_cast<IMFMediaSourceEx*>(this);
            AddRef();
            return S_OK;
        }
        if (riid == __uuidof(IKsControl)) {
            *object = static_cast<IKsControl*>(this);
            AddRef();
            return S_OK;
        }
        if (riid == __uuidof(IMFGetService)) {
            *object = static_cast<IMFGetService*>(this);
            AddRef();
            return S_OK;
        }
        if (firstTime(std::string("Source.QI") + guidText(riid))) trace("Source.QI unsupported", &riid);
        *object = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG count = --refs_;
        if (count == 0) delete this;
        return count;
    }

    // IMFMediaEventGenerator
    STDMETHODIMP GetEvent(DWORD flags, IMFMediaEvent** event) override {
        return events_->GetEvent(flags, event);
    }
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state) override {
        return events_->BeginGetEvent(callback, state);
    }
    STDMETHODIMP EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event) override {
        return events_->EndGetEvent(result, event);
    }
    STDMETHODIMP QueueEvent(MediaEventType type, REFGUID extended, HRESULT status,
                            const PROPVARIANT* value) override {
        return events_->QueueEventParamVar(type, extended, status, value);
    }

    // IMFMediaSource
    STDMETHODIMP GetCharacteristics(DWORD* characteristics) override {
        if (!characteristics) return E_POINTER;
        std::lock_guard lock(mutex_);
        if (shut_) return MF_E_SHUTDOWN;
        *characteristics = MFMEDIASOURCE_IS_LIVE;
        return S_OK;
    }

    STDMETHODIMP CreatePresentationDescriptor(IMFPresentationDescriptor** descriptor) override {
        if (!descriptor) return E_POINTER;
        std::lock_guard lock(mutex_);
        if (shut_) return MF_E_SHUTDOWN;
        ComPtr<IMFPresentationDescriptor> presentation;
        IMFStreamDescriptor* streams[] = {descriptor_.Get()};
        RETURN_IF_FAILED(MFCreatePresentationDescriptor(1, streams, &presentation));
        RETURN_IF_FAILED(presentation->SelectStream(0));
        *descriptor = presentation.Detach();
        return S_OK;
    }

    STDMETHODIMP Start(IMFPresentationDescriptor* presentation, const GUID* timeFormat,
                       const PROPVARIANT* startPosition) override {
        // Live source: the start position is ignored; only the default time format is accepted.
        (void)startPosition;
        trace("Source.Start");
        if (!presentation) return E_INVALIDARG;
        if (timeFormat && *timeFormat != GUID_NULL) return MF_E_UNSUPPORTED_TIME_FORMAT;
        std::lock_guard lock(mutex_);
        if (shut_) return MF_E_SHUTDOWN;
        BOOL selected = FALSE;
        ComPtr<IMFStreamDescriptor> streamDescriptor;
        RETURN_IF_FAILED(presentation->GetStreamDescriptorByIndex(0, &selected, &streamDescriptor));
        if (!selected) return S_OK;
        // The first Start announces the stream; any later Start on the same source (another client)
        // reports it as updated, as the media source contract requires.
        RETURN_IF_FAILED(events_->QueueEventParamUnk(streamAnnounced_ ? MEUpdatedStream : MENewStream, GUID_NULL, S_OK,
                                                     stream_.Get()));
        streamAnnounced_ = true;
        stream_->start();
        PROPVARIANT empty;
        PropVariantInit(&empty);
        return events_->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, &empty);
    }

    STDMETHODIMP Stop() override {
        trace("Source.Stop");
        std::lock_guard lock(mutex_);
        if (shut_) return MF_E_SHUTDOWN;
        stream_->halt();
        PROPVARIANT empty;
        PropVariantInit(&empty);
        return events_->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, &empty);
    }

    STDMETHODIMP Pause() override { trace("Source.Pause"); return MF_E_INVALID_STATE_TRANSITION; }

    STDMETHODIMP Shutdown() override {
        trace("Source.Shutdown");
        std::lock_guard lock(mutex_);
        if (shut_) return MF_E_SHUTDOWN;
        shut_ = true;
        stream_->detach();
        return events_->Shutdown();
    }

    // IMFMediaSourceEx
    STDMETHODIMP GetSourceAttributes(IMFAttributes** attributes) override {
        if (!attributes) return E_POINTER;
        *attributes = nullptr;
        std::lock_guard lock(mutex_);
        if (shut_) return MF_E_SHUTDOWN;
        RETURN_IF_FAILED(MFCreateAttributes(attributes, 1));
        return attributes_->CopyAllItems(*attributes);
    }
    STDMETHODIMP GetStreamAttributes(DWORD streamId, IMFAttributes** attributes) override {
        if (!attributes) return E_POINTER;
        *attributes = nullptr;
        if (streamId != 0) return MF_E_INVALIDSTREAMNUMBER;
        return stream_->copyAttributes(attributes);
    }
    STDMETHODIMP SetD3DManager(IUnknown* manager) override {
        // Frames are produced in system memory; the Frame Server's device manager is not needed.
        (void)manager;
        return S_OK;
    }

    // IMFGetService: no services offered, as in the Microsoft sample.
    STDMETHODIMP GetService(REFGUID service, REFIID riid, LPVOID* object) override {
        if (firstTime("Svc" + guidText(service) + guidText(riid))) trace("Source.GetService", &service, &riid);
        if (!object) return E_POINTER;
        *object = nullptr;
        return MF_E_UNSUPPORTED_SERVICE;
    }

    // IKsControl: no custom properties, methods or events in phase 2.
    STDMETHODIMP KsProperty(PKSPROPERTY property, ULONG, LPVOID, ULONG, ULONG* bytesReturned) override {
        if (property && firstTime("Ks" + guidText(property->Set) + std::to_string(property->Id))) trace("Source.KsProperty", &property->Set, nullptr, static_cast<long>(property->Id));
        if (bytesReturned) *bytesReturned = 0;
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }
    STDMETHODIMP KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG* bytesReturned) override {
        if (bytesReturned) *bytesReturned = 0;
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }
    STDMETHODIMP KsEvent(PKSEVENT, ULONG, LPVOID, ULONG, ULONG* bytesReturned) override {
        if (bytesReturned) *bytesReturned = 0;
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }

    // Called by the stream when the Frame Server asks for its source.
    HRESULT queryOwner(IMFMediaSource** source) {
        return QueryInterface(IID_PPV_ARGS(source));
    }

private:
    std::atomic<ULONG> refs_{1};
    std::mutex mutex_;
    ComPtr<IMFMediaEventQueue> events_;
    ComPtr<IMFAttributes> attributes_;
    ComPtr<IMFStreamDescriptor> descriptor_;
    ComPtr<CameraStream> stream_;
    bool streamAnnounced_ = false;
    bool shut_ = false;
};

STDMETHODIMP CameraStream::GetMediaSource(IMFMediaSource** source) {
    if (!source) return E_POINTER;
    std::lock_guard lock(mutex_);
    if (!owner_) return MF_E_SHUTDOWN;
    return owner_->queryOwner(source);
}

HRESULT createSource(REFIID riid, void** object) {
    auto* source = new CameraSource();
    HRESULT hr = source->initialize();
    if (SUCCEEDED(hr)) hr = source->QueryInterface(riid, object);
    source->Release();
    return hr;
}

// The Windows 11 Frame Server creates the registered CLSID as an IMFActivate and calls
// ActivateObject to obtain the media source (same shape as Microsoft's VCamSample).
// Attribute methods delegate to a plain attribute store.
class Activator final : public IMFActivate {
public:
    Activator() { liveObjects.fetch_add(1); }
    ~Activator() { liveObjects.fetch_sub(1); }

    HRESULT initialize() { return MFCreateAttributes(&attributes_, 0); }

    STDMETHODIMP QueryInterface(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFActivate) || riid == __uuidof(IMFAttributes)) {
            *object = static_cast<IMFActivate*>(this);
            AddRef();
            return S_OK;
        }
        if (firstTime(std::string("Activator.QI") + guidText(riid))) trace("Activator.QI unsupported", &riid);
        *object = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG count = --refs_;
        if (count == 0) delete this;
        return count;
    }

    // IMFActivate
    STDMETHODIMP ActivateObject(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        trace("Activator.ActivateObject", &riid);
        return createSource(riid, object);
    }
    STDMETHODIMP ShutdownObject() override { trace("Activator.ShutdownObject"); return S_OK; }
    STDMETHODIMP DetachObject() override { trace("Activator.DetachObject"); return S_OK; }

    // IMFAttributes
    STDMETHODIMP GetItem(REFGUID key, PROPVARIANT* value) override { return attributes_->GetItem(key, value); }
    STDMETHODIMP GetItemType(REFGUID key, MF_ATTRIBUTE_TYPE* type) override { return attributes_->GetItemType(key, type); }
    STDMETHODIMP CompareItem(REFGUID key, REFPROPVARIANT value, BOOL* result) override { return attributes_->CompareItem(key, value, result); }
    STDMETHODIMP Compare(IMFAttributes* theirs, MF_ATTRIBUTES_MATCH_TYPE type, BOOL* result) override { return attributes_->Compare(theirs, type, result); }
    STDMETHODIMP GetUINT32(REFGUID key, UINT32* value) override { return attributes_->GetUINT32(key, value); }
    STDMETHODIMP GetUINT64(REFGUID key, UINT64* value) override { return attributes_->GetUINT64(key, value); }
    STDMETHODIMP GetDouble(REFGUID key, double* value) override { return attributes_->GetDouble(key, value); }
    STDMETHODIMP GetGUID(REFGUID key, GUID* value) override { return attributes_->GetGUID(key, value); }
    STDMETHODIMP GetStringLength(REFGUID key, UINT32* length) override { return attributes_->GetStringLength(key, length); }
    STDMETHODIMP GetString(REFGUID key, LPWSTR buffer, UINT32 size, UINT32* length) override { return attributes_->GetString(key, buffer, size, length); }
    STDMETHODIMP GetAllocatedString(REFGUID key, LPWSTR* value, UINT32* length) override { return attributes_->GetAllocatedString(key, value, length); }
    STDMETHODIMP GetBlobSize(REFGUID key, UINT32* size) override { return attributes_->GetBlobSize(key, size); }
    STDMETHODIMP GetBlob(REFGUID key, UINT8* buffer, UINT32 size, UINT32* written) override { return attributes_->GetBlob(key, buffer, size, written); }
    STDMETHODIMP GetAllocatedBlob(REFGUID key, UINT8** buffer, UINT32* size) override { return attributes_->GetAllocatedBlob(key, buffer, size); }
    STDMETHODIMP GetUnknown(REFGUID key, REFIID riid, LPVOID* object) override { return attributes_->GetUnknown(key, riid, object); }
    STDMETHODIMP SetItem(REFGUID key, REFPROPVARIANT value) override { return attributes_->SetItem(key, value); }
    STDMETHODIMP DeleteItem(REFGUID key) override { return attributes_->DeleteItem(key); }
    STDMETHODIMP DeleteAllItems() override { return attributes_->DeleteAllItems(); }
    STDMETHODIMP SetUINT32(REFGUID key, UINT32 value) override { return attributes_->SetUINT32(key, value); }
    STDMETHODIMP SetUINT64(REFGUID key, UINT64 value) override { return attributes_->SetUINT64(key, value); }
    STDMETHODIMP SetDouble(REFGUID key, double value) override { return attributes_->SetDouble(key, value); }
    STDMETHODIMP SetGUID(REFGUID key, REFGUID value) override { return attributes_->SetGUID(key, value); }
    STDMETHODIMP SetString(REFGUID key, LPCWSTR value) override { return attributes_->SetString(key, value); }
    STDMETHODIMP SetBlob(REFGUID key, const UINT8* buffer, UINT32 size) override { return attributes_->SetBlob(key, buffer, size); }
    STDMETHODIMP SetUnknown(REFGUID key, IUnknown* object) override { return attributes_->SetUnknown(key, object); }
    STDMETHODIMP LockStore() override { return attributes_->LockStore(); }
    STDMETHODIMP UnlockStore() override { return attributes_->UnlockStore(); }
    STDMETHODIMP GetCount(UINT32* count) override { return attributes_->GetCount(count); }
    STDMETHODIMP GetItemByIndex(UINT32 index, GUID* key, PROPVARIANT* value) override { return attributes_->GetItemByIndex(index, key, value); }
    STDMETHODIMP CopyAllItems(IMFAttributes* destination) override { return attributes_->CopyAllItems(destination); }

private:
    std::atomic<ULONG> refs_{1};
    ComPtr<IMFAttributes> attributes_;
};

HRESULT createActivator(REFIID riid, void** object) {
    auto* activator = new Activator();
    HRESULT hr = activator->initialize();
    if (SUCCEEDED(hr)) hr = activator->QueryInterface(riid, object);
    activator->Release();
    return hr;
}

class ClassFactory final : public IClassFactory {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IClassFactory)) {
            *object = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override { return --refs_; }  // static lifetime: never deleted

    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        if (riid == __uuidof(IMFActivate) || riid == __uuidof(IMFAttributes)) return createActivator(riid, object);
        return createSource(riid, object);
    }
    STDMETHODIMP LockServer(BOOL lock) override {
        (void)lock;
        return S_OK;
    }

private:
    std::atomic<ULONG> refs_{1};
};

ClassFactory factory;

}  // namespace
}  // namespace webcam::source

extern "C" HRESULT __stdcall DllGetClassObject(REFCLSID clsid, REFIID riid, void** object) {
    if (!object) return E_POINTER;
    *object = nullptr;
    if (!IsEqualGUID(clsid, webcam::source::kSourceClsid)) return CLASS_E_CLASSNOTAVAILABLE;
    return webcam::source::factory.QueryInterface(riid, object);
}

extern "C" HRESULT __stdcall DllCanUnloadNow() {
    return webcam::source::liveObjects.load() == 0 ? S_OK : S_FALSE;
}
