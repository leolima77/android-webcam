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
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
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

    for (unsigned dy = 0; dy < drawHeight; ++dy) {
        const unsigned sy = dy * frame.height / drawHeight;
        const uint8_t* source = frame.luma + static_cast<size_t>(sy) * frame.stride;
        uint8_t* target = luma + static_cast<size_t>(originY + dy) * kWidth + originX;
        for (unsigned dx = 0; dx < drawWidth; ++dx) {
            target[dx] = source[static_cast<size_t>(dx) * frame.width / drawWidth];
        }
    }
    for (unsigned cy = 0; cy < drawHeight / 2; ++cy) {
        const unsigned sy = (2 * cy) * frame.height / drawHeight;
        const uint8_t* source = frame.chroma + static_cast<size_t>(sy / 2) * frame.stride;
        uint8_t* target = chroma + static_cast<size_t>(originY / 2 + cy) * kWidth + originX;
        for (unsigned cx = 0; cx < drawWidth / 2; ++cx) {
            const unsigned sx = (2 * cx * frame.width / drawWidth) & ~1u;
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
    sample->SetSampleTime(static_cast<LONGLONG>(index) * frameDuration);
    sample->SetSampleDuration(frameDuration);
    sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
    return sample;
}

class CameraSource;

// Produces frames only while the Frame Server has outstanding RequestSample tokens.
// Frames are real-time paced: when no token is waiting, the frame slot is skipped.
class CameraStream final : public IMFMediaStream {
public:
    CameraStream(CameraSource* owner, IMFStreamDescriptor* descriptor, IMFMediaEventQueue* events)
        : owner_(owner), descriptor_(descriptor), events_(events) {}

    ~CameraStream() { halt(); }

    STDMETHODIMP QueryInterface(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaEventGenerator) ||
            riid == __uuidof(IMFMediaStream)) {
            *object = static_cast<IMFMediaStream*>(this);
            AddRef();
            return S_OK;
        }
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
        tokens_.emplace_back(token);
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
        if (running_ || !owner_) return;
        running_ = true;
        PROPVARIANT empty;
        PropVariantInit(&empty);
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
        for (std::jthread* thread : {&worker, &phone}) {
            thread->request_stop();
            if (thread->joinable()) thread->join();
        }
    }

    void detach() {
        halt();
        std::lock_guard lock(mutex_);
        owner_ = nullptr;
        tokens_.clear();
    }

private:
    // Keeps the latest phone frame (letterboxed) for the pacing thread. Reconnects every second.
    void receivePhone(std::stop_token stop) {
        while (!stop.stop_requested()) {
            try {
                webcam::receiveFrames(phonePort, stop, [this, stop](const webcam::Nv12Frame& frame) {
                    if (stop.stop_requested()) return false;
                    auto canvas = std::make_shared<Nv12Buffer>(toCanvas(frame));
                    std::lock_guard lock(frameMutex_);
                    latest_ = std::move(canvas);
                    return true;
                });
            } catch (const std::exception&) {
                // No phone or a dropped link: fall back to the placeholder until the next attempt.
                std::lock_guard lock(frameMutex_);
                latest_.reset();
            }
            for (int i = 0; i < 10 && !stop.stop_requested(); ++i) std::this_thread::sleep_for(100ms);
        }
    }

    void run(std::stop_token stop) {
        const auto period = nanoseconds(1'000'000'000LL / kFps);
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
                    events_->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, sample.Get());
                }
            }
            ++index;
            next += period;
            const auto now = steady_clock::now();
            if (next < now) next = now;
            std::this_thread::sleep_until(next);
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
    bool running_ = false;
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
        if (!presentation) return E_INVALIDARG;
        if (timeFormat && *timeFormat != GUID_NULL) return MF_E_UNSUPPORTED_TIME_FORMAT;
        std::lock_guard lock(mutex_);
        if (shut_) return MF_E_SHUTDOWN;
        BOOL selected = FALSE;
        ComPtr<IMFStreamDescriptor> streamDescriptor;
        RETURN_IF_FAILED(presentation->GetStreamDescriptorByIndex(0, &selected, &streamDescriptor));
        if (!selected) return S_OK;
        if (!streamAnnounced_) {
            RETURN_IF_FAILED(events_->QueueEventParamUnk(MENewStream, GUID_NULL, S_OK, stream_.Get()));
            streamAnnounced_ = true;
        }
        stream_->start();
        PROPVARIANT empty;
        PropVariantInit(&empty);
        return events_->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, &empty);
    }

    STDMETHODIMP Stop() override {
        std::lock_guard lock(mutex_);
        if (shut_) return MF_E_SHUTDOWN;
        stream_->halt();
        PROPVARIANT empty;
        PropVariantInit(&empty);
        return events_->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, &empty);
    }

    STDMETHODIMP Pause() override { return MF_E_INVALID_STATE_TRANSITION; }

    STDMETHODIMP Shutdown() override {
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
    STDMETHODIMP GetService(REFGUID, REFIID, LPVOID* object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        return MF_E_UNSUPPORTED_SERVICE;
    }

    // IKsControl: no custom properties, methods or events in phase 2.
    STDMETHODIMP KsProperty(PKSPROPERTY, ULONG, LPVOID, ULONG, ULONG* bytesReturned) override {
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
