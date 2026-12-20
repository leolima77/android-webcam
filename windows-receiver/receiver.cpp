#include "receiver.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <d3d11.h>
#include <dxgi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wmcodecdsp.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace webcam {
namespace {

using Microsoft::WRL::ComPtr;
using namespace std::chrono_literals;

constexpr uint32_t maxPayload = 16 * 1024 * 1024;
constexpr uint8_t keyframeFlag = 1;
constexpr uint8_t configFlag = 2;

void check(HRESULT result, const char* operation) {
    if (SUCCEEDED(result)) return;
    char code[12]{};
    std::snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(result));
    throw std::runtime_error(std::string(operation) + " (" + code + ")");
}

void socketError(const char* operation, int code = WSAGetLastError()) {
    throw std::runtime_error(std::string(operation) + " (Winsock " + std::to_string(code) + ")");
}

struct Runtime {
    Runtime() {
        WSADATA data{};
        const int error = WSAStartup(MAKEWORD(2, 2), &data);
        if (error) socketError("WSAStartup", error);
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(com)) {
            WSACleanup();
            check(com, "CoInitializeEx");
        }
        const HRESULT mf = MFStartup(MF_VERSION);
        if (FAILED(mf)) {
            CoUninitialize();
            WSACleanup();
            check(mf, "MFStartup");
        }
    }

    ~Runtime() {
        MFShutdown();
        CoUninitialize();
        WSACleanup();
    }
};

struct Socket {
    SOCKET handle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ~Socket() { if (handle != INVALID_SOCKET) closesocket(handle); }
};

void waitReady(SOCKET socket, bool connecting, std::stop_token stop) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!stop.stop_requested()) {
        fd_set ready{};
        fd_set errors{};
        FD_SET(socket, &ready);
        FD_SET(socket, &errors);
        timeval interval{0, 100000};
        const int result = select(0, connecting ? nullptr : &ready,
                                  connecting ? &ready : nullptr, &errors, &interval);
        if (result == SOCKET_ERROR) socketError("select");
        if (result > 0) return;
        if (std::chrono::steady_clock::now() >= deadline) {
            throw std::runtime_error("Time limit waiting for WCM1 data");
        }
    }
    throw std::runtime_error("Receiver stopped");
}

void connectLocal(SOCKET socket, uint16_t port, std::stop_token stop) {
    if (socket == INVALID_SOCKET) socketError("socket");
    u_long nonblocking = 1;
    if (ioctlsocket(socket, FIONBIO, &nonblocking) != 0) socketError("ioctlsocket");
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(socket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0) return;
    const int connectError = WSAGetLastError();
    if (connectError != WSAEWOULDBLOCK) socketError("connect", connectError);
    waitReady(socket, true, stop);
    int status = 0;
    int length = sizeof(status);
    if (getsockopt(socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&status), &length) != 0) {
        socketError("getsockopt");
    }
    if (status) socketError("connect", status);
}

void readExactly(SOCKET socket, std::span<uint8_t> bytes, std::stop_token stop) {
    while (!bytes.empty()) {
        waitReady(socket, false, stop);
        const int count = recv(socket, reinterpret_cast<char*>(bytes.data()),
                               static_cast<int>(bytes.size()), 0);
        if (count == 0) throw std::runtime_error("WCM1 connection closed");
        if (count == SOCKET_ERROR) {
            const int error = WSAGetLastError();
            if (error == WSAEWOULDBLOCK) continue;
            socketError("recv", error);
        }
        bytes = bytes.subspan(static_cast<size_t>(count));
    }
}

uint64_t bigEndian(std::span<const uint8_t> bytes) {
    uint64_t value = 0;
    for (uint8_t byte : bytes) value = (value << 8) | byte;
    return value;
}

struct LockedBuffer {
    explicit LockedBuffer(IMFMediaBuffer* buffer) : buffer(buffer) {
        check(buffer->Lock(&bytes, nullptr, &length), "IMFMediaBuffer::Lock");
    }
    ~LockedBuffer() { buffer->Unlock(); }

    IMFMediaBuffer* buffer;
    BYTE* bytes = nullptr;
    DWORD length = 0;
};

// --- Decoder mode ---------------------------------------------------------------------------------

DecoderMode parseMode(const std::string& text, DecoderMode fallback) {
    std::string lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower == "software" || lower == "sw") return DecoderMode::Software;
    if (lower == "hardware" || lower == "hw" || lower == "gpu") return DecoderMode::Hardware;
    if (lower == "auto") return DecoderMode::Auto;
    return fallback;
}

// Environment variable first, then HKLM\SOFTWARE\AndroidWebcam "Decoder" (the Frame Server service
// has no useful environment, so the registry is the way to force a mode there).
DecoderMode resolveMode(DecoderMode requested) {
    char buffer[32]{};
    if (GetEnvironmentVariableA("WEBCAM_DECODER", buffer, sizeof(buffer)) > 0) {
        return parseMode(buffer, requested);
    }
    DWORD size = sizeof(buffer) - 1;
    if (RegGetValueA(HKEY_LOCAL_MACHINE, "SOFTWARE\\AndroidWebcam", "Decoder", RRF_RT_REG_SZ, nullptr, buffer, &size) == ERROR_SUCCESS) {
        return parseMode(buffer, requested);
    }
    return requested;
}

// --- GPU decoding ---------------------------------------------------------------------------------

// One D3D11 device and DXGI device manager shared by every decoder in the process. It is created
// once and intentionally never destroyed: the DLL may be unloaded while Media Foundation is already
// shutting down, and releasing GPU objects at that point is not worth the risk.
struct HardwareContext {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IMFDXGIDeviceManager> manager;
    UINT vendorId = 0;  // PCI vendor of the adapter this device was created on
};

constexpr UINT kVendorIntel = 0x8086;

// PCI vendor id of the adapter behind a D3D11 device (0 when unknown). WEBCAM_TEST_VENDOR (hex) overrides
// it so the vendor gate can be exercised on a machine that has only one kind of GPU; test use only.
UINT adapterVendor(ID3D11Device* device) {
    char text[16]{};
    if (GetEnvironmentVariableA("WEBCAM_TEST_VENDOR", text, sizeof(text)) > 0) {
        return static_cast<UINT>(std::strtoul(text, nullptr, 16));
    }
    ComPtr<IDXGIDevice> dxgiDevice;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgiDevice))) &&
        SUCCEEDED(dxgiDevice->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetDesc(&desc))) {
        return desc.VendorId;
    }
    return 0;
}

std::atomic<bool> hardwareBroken{false};

// Automatic mode only trusts the GPU path on Intel adapters: the chroma plane position of the decoder
// texture was confirmed on Intel drivers only, and a wrong guess shows corrupt colour without any
// error, so there would be no fallback. anyVendor (explicit "hardware" mode) skips that check.
HardwareContext* hardwareContext(std::string& why, bool anyVendor) {
    static std::mutex mutex;
    static HardwareContext* context = nullptr;
    std::lock_guard lock(mutex);
    auto gated = [&](HardwareContext* ready) -> HardwareContext* {
        if (ready && !anyVendor && ready->vendorId != kVendorIntel) {
            char id[16];
            std::snprintf(id, sizeof(id), "0x%04X", ready->vendorId);
            why = std::string("non-Intel GPU (vendor ") + id + ") is not validated; set Decoder=hardware to force it";
            return nullptr;
        }
        return ready;
    };
    if (context) return gated(context);
    if (hardwareBroken) {
        why = "GPU decoding was disabled after an earlier failure";
        return nullptr;
    }
    auto created = std::make_unique<HardwareContext>();
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                                   &created->device, nullptr, &created->context);
    if (FAILED(hr)) {
        char code[32];
        std::snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(hr));
        why = std::string("D3D11CreateDevice failed (") + code + ")";
        hardwareBroken = true;
        return nullptr;
    }
    ComPtr<ID3D10Multithread> multithread;
    if (SUCCEEDED(created->device.As(&multithread))) multithread->SetMultithreadProtected(TRUE);
    UINT token = 0;
    hr = MFCreateDXGIDeviceManager(&token, &created->manager);
    if (SUCCEEDED(hr)) hr = created->manager->ResetDevice(created->device.Get(), token);
    if (FAILED(hr)) {
        char code[32];
        std::snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(hr));
        why = std::string("DXGI device manager failed (") + code + ")";
        hardwareBroken = true;
        return nullptr;
    }
    created->vendorId = adapterVendor(created->device.Get());
    context = created.release();
    return gated(context);
}

class Decoder {
public:
    // Throws if hardware was requested and cannot be set up.
    Decoder(bool hardware, std::string& hardwareFailure, bool anyVendor = true) {
        check(CoCreateInstance(CLSID_CMSH264DecoderMFT, nullptr, CLSCTX_INPROC_SERVER,
                               IID_PPV_ARGS(&transform_)), "Create H.264 decoder");
        ComPtr<IMFAttributes> attributes;
        if (SUCCEEDED(transform_->GetAttributes(&attributes))) {
            attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
            if (hardware) {
                hardware_ = hardwareContext(hardwareFailure, anyVendor);
                UINT32 aware = 0;
                if (hardware_ && (FAILED(attributes->GetUINT32(MF_SA_D3D11_AWARE, &aware)) || !aware)) {
                    hardwareFailure = "the H.264 decoder is not D3D11 aware";
                    hardware_ = nullptr;
                }
                if (hardware_) {
                    const HRESULT hr = transform_->ProcessMessage(
                        MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(hardware_->manager.Get()));
                    if (FAILED(hr)) {
                        char code[32];
                        std::snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(hr));
                        hardwareFailure = std::string("MFT_MESSAGE_SET_D3D_MANAGER failed (") + code + ")";
                        hardware_ = nullptr;
                    }
                }
            }
        }
        if (hardware && !hardware_) throw std::runtime_error(hardwareFailure);
        ComPtr<IMFMediaType> type;
        check(MFCreateMediaType(&type), "Create H.264 media type");
        check(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), "Set video major type");
        check(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264), "Set H.264 subtype");
        check(transform_->SetInputType(0, type.Get(), 0), "Set H.264 input type");
        selectOutput();
        check(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0), "Begin decoding");
        check(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0), "Start decoding");
    }

    bool hardware() const { return hardware_ != nullptr; }
    uint64_t framesDecoded() const { return frames_; }

    bool submit(std::span<const uint8_t> payload, std::span<const uint8_t> config,
                int64_t pts, bool keyframe, const FrameCallback& onFrame) {
        const auto size = static_cast<DWORD>(payload.size() + config.size());
        ComPtr<IMFMediaBuffer> buffer;
        check(MFCreateMemoryBuffer(size, &buffer), "Allocate H.264 sample");
        {
            LockedBuffer lock(buffer.Get());
            if (!config.empty()) std::memcpy(lock.bytes, config.data(), config.size());
            std::memcpy(lock.bytes + config.size(), payload.data(), payload.size());
        }
        check(buffer->SetCurrentLength(size), "Set H.264 sample length");
        ComPtr<IMFSample> sample;
        check(MFCreateSample(&sample), "Create H.264 sample");
        check(sample->AddBuffer(buffer.Get()), "Attach H.264 buffer");
        check(sample->SetSampleTime(pts), "Set H.264 timestamp");
        if (keyframe) check(sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE), "Set keyframe flag");

        HRESULT result = transform_->ProcessInput(0, sample.Get(), 0);
        if (result == MF_E_NOTACCEPTING) {
            if (!output(onFrame)) return false;
            result = transform_->ProcessInput(0, sample.Get(), 0);
        }
        check(result, "Decode H.264 input");
        return output(onFrame);
    }

private:
    void selectOutput() {
        for (DWORD i = 0; ; ++i) {
            ComPtr<IMFMediaType> type;
            check(transform_->GetOutputAvailableType(0, i, &type), "Find NV12 decoder output");
            GUID subtype{};
            if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) || subtype != MFVideoFormat_NV12) continue;
            check(transform_->SetOutputType(0, type.Get(), 0), "Set NV12 decoder output");
            outputType_ = std::move(type);
            break;
        }

        check(transform_->GetOutputStreamInfo(0, &outputInfo_), "Get decoder output buffer requirements");
        outputBuffer_.Reset();
        if (!(outputInfo_.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES |
                                     MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES))) {
            const DWORD alignment = outputInfo_.cbAlignment ? outputInfo_.cbAlignment - 1 : 0;
            check(MFCreateAlignedMemoryBuffer(outputInfo_.cbSize, alignment, &outputBuffer_),
                  "Allocate NV12 decoder output");
        }
    }

    bool output(const FrameCallback& onFrame) {
        for (;;) {
            ComPtr<IMFSample> outputSample;
            if (outputBuffer_) {
                check(outputBuffer_->SetCurrentLength(0), "Reset NV12 buffer length");
                check(MFCreateSample(&outputSample), "Create NV12 sample");
                check(outputSample->AddBuffer(outputBuffer_.Get()), "Attach NV12 buffer");
            }
            MFT_OUTPUT_DATA_BUFFER data{};
            data.pSample = outputSample.Get();
            DWORD status = 0;
            const HRESULT result = transform_->ProcessOutput(0, 1, &data, &status);
            ComPtr<IMFSample> decoderSample;
            if (data.pSample != outputSample.Get()) decoderSample.Attach(data.pSample);
            if (data.pEvents) data.pEvents->Release();
            if (result == MF_E_TRANSFORM_NEED_MORE_INPUT) return true;
            if (result == MF_E_TRANSFORM_STREAM_CHANGE) {
                selectOutput();
                continue;
            }
            check(result, "Decode NV12 output");
            if (data.pSample && data.dwStatus != MFT_OUTPUT_DATA_BUFFER_NO_SAMPLE) {
                ++frames_;
                if (!deliver(data.pSample, onFrame)) return false;
            }
        }
    }

    struct Geometry {
        UINT32 width = 0, height = 0;          // coded size from the media type
        unsigned left = 0, top = 0;            // visible rectangle
        unsigned visibleWidth = 0, visibleHeight = 0;
        bool fullRange = false;
        bool bt709 = false;
    };

    Geometry geometry() const {
        Geometry g;
        check(MFGetAttributeSize(outputType_.Get(), MF_MT_FRAME_SIZE, &g.width, &g.height), "Get frame size");
        if (!g.width || !g.height || g.width > 8192 || g.height > 8192) {
            throw std::runtime_error("Invalid NV12 frame dimensions");
        }
        UINT32 nominal = MFNominalRange_Unknown;
        UINT32 matrix = MFVideoTransferMatrix_Unknown;
        outputType_->GetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, &nominal);
        outputType_->GetUINT32(MF_MT_YUV_MATRIX, &matrix);
        g.visibleWidth = g.width;
        g.visibleHeight = g.height;
        MFVideoArea aperture{};
        if (SUCCEEDED(outputType_->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE,
                                           reinterpret_cast<UINT8*>(&aperture), sizeof(aperture), nullptr)) ||
            SUCCEEDED(outputType_->GetBlob(MF_MT_GEOMETRIC_APERTURE,
                                           reinterpret_cast<UINT8*>(&aperture), sizeof(aperture), nullptr))) {
            const auto x = aperture.OffsetX.value;
            const auto y = aperture.OffsetY.value;
            if (x >= 0 && y >= 0 && x % 2 == 0 && y % 2 == 0 &&
                aperture.Area.cx > 0 && aperture.Area.cy > 0 &&
                static_cast<unsigned>(x) <= g.width && static_cast<unsigned>(y) <= g.height &&
                static_cast<unsigned>(aperture.Area.cx) <= g.width - x &&
                static_cast<unsigned>(aperture.Area.cy) <= g.height - y) {
                g.left = x;
                g.top = y;
                g.visibleWidth = aperture.Area.cx;
                g.visibleHeight = aperture.Area.cy;
            }
        }
        g.fullRange = nominal == MFNominalRange_0_255;
        g.bt709 = matrix == MFVideoTransferMatrix_BT709 ||
                  (matrix == MFVideoTransferMatrix_Unknown && g.visibleHeight >= 720);
        return g;
    }

    bool deliver(IMFSample* sample, const FrameCallback& onFrame) {
        const Geometry g = geometry();
        LONGLONG pts = 0;
        check(sample->GetSampleTime(&pts), "Get decoded timestamp");
        ComPtr<IMFMediaBuffer> first;
        check(sample->GetBufferByIndex(0, &first), "Get NV12 buffer");
        ComPtr<IMFDXGIBuffer> dxgi;
        if (hardware_ && SUCCEEDED(first.As(&dxgi))) return deliverTexture(dxgi.Get(), g, pts, onFrame);
        return deliverMemory(sample, g, pts, onFrame);
    }

    bool deliverMemory(IMFSample* sample, const Geometry& g, LONGLONG pts, const FrameCallback& onFrame) {
        UINT32 stride = (g.width + 1) & ~1u;
        outputType_->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride);
        if (stride < g.width || stride > 32768 || stride % 2) {
            throw std::runtime_error("Invalid NV12 stride");
        }
        ComPtr<IMFMediaBuffer> buffer;
        check(sample->ConvertToContiguousBuffer(&buffer), "Get NV12 buffer");
        LockedBuffer lock(buffer.Get());
        const size_t lumaBytes = static_cast<size_t>(stride) * g.height;
        const size_t chromaBytes = static_cast<size_t>(stride) * ((g.height + 1) / 2);
        if (lock.length < lumaBytes + chromaBytes) throw std::runtime_error("Incomplete NV12 buffer");
        const auto* luma = lock.bytes + static_cast<size_t>(stride) * g.top + g.left;
        const auto* chroma = lock.bytes + lumaBytes + static_cast<size_t>(stride) * (g.top / 2) + g.left;
        return onFrame({luma, chroma, stride, g.visibleWidth, g.visibleHeight, pts, g.fullRange, g.bt709});
    }

    // The GPU decoder returns a texture. It is copied to a CPU-readable staging texture so the rest of
    // the pipeline (which works on NV12 bytes) is unchanged.
    bool deliverTexture(IMFDXGIBuffer* dxgi, const Geometry& g, LONGLONG pts, const FrameCallback& onFrame) {
        ComPtr<ID3D11Texture2D> texture;
        check(dxgi->GetResource(IID_PPV_ARGS(&texture)), "Get decoder texture");
        UINT index = 0;
        check(dxgi->GetSubresourceIndex(&index), "Get decoder texture index");
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        if (!staging_ || stagingDesc_.Width != desc.Width || stagingDesc_.Height != desc.Height ||
            stagingDesc_.Format != desc.Format) {
            D3D11_TEXTURE2D_DESC stagingDesc = desc;
            stagingDesc.ArraySize = 1;
            stagingDesc.MipLevels = 1;
            stagingDesc.Usage = D3D11_USAGE_STAGING;
            stagingDesc.BindFlags = 0;
            stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            stagingDesc.MiscFlags = 0;
            staging_.Reset();
            check(hardware_->device->CreateTexture2D(&stagingDesc, nullptr, &staging_), "Create staging texture");
            stagingDesc_ = stagingDesc;
        }
        ID3D11DeviceContext* context = hardware_->context.Get();
        context->CopySubresourceRegion(staging_.Get(), 0, 0, 0, 0, texture.Get(), index, nullptr);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(context->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Map staging texture");
        struct Unmap {
            ID3D11DeviceContext* context;
            ID3D11Texture2D* texture;
            ~Unmap() { context->Unmap(texture, 0); }
        } unmap{context, staging_.Get()};
        const auto stride = static_cast<size_t>(mapped.RowPitch);
        const auto* base = static_cast<const uint8_t*>(mapped.pData);
        const auto* luma = base + stride * g.top + g.left;
        const auto* chroma = base + stride * desc.Height + stride * (g.top / 2) + g.left;
        return onFrame({luma, chroma, stride, g.visibleWidth, g.visibleHeight, pts, g.fullRange, g.bt709});
    }

    ComPtr<IMFTransform> transform_;
    ComPtr<IMFMediaType> outputType_;
    ComPtr<IMFMediaBuffer> outputBuffer_;
    MFT_OUTPUT_STREAM_INFO outputInfo_{};
    HardwareContext* hardware_ = nullptr;
    ComPtr<ID3D11Texture2D> staging_;
    D3D11_TEXTURE2D_DESC stagingDesc_{};
    uint64_t frames_ = 0;
};

// --- Packet queue ---------------------------------------------------------------------------------

struct Packet {
    std::vector<uint8_t> data;
    int64_t pts = 0;
    bool key = false;
    uint64_t configGeneration = 0;
};

struct Shared {
    std::mutex mutex;
    std::condition_variable_any ready;
    std::deque<Packet> queue;
    std::vector<uint8_t> config;
    uint64_t configGeneration = 0;
    bool needKeyframe = false;  // set when packets were dropped without a keyframe to resume from
    bool finished = false;
    std::exception_ptr error;
    uint64_t skipped = 0;
};

}  // namespace

void receiveFrames(uint16_t port, std::stop_token stop, const FrameCallback& onFrame,
                   const ReceiveOptions& options) {
    const auto say = [&](const std::string& text) { if (options.log) options.log(text); };
    Runtime runtime;
    Socket socket;
    connectLocal(socket.handle, port, stop);

    std::array<uint8_t, 4> magic{};
    readExactly(socket.handle, magic, stop);
    if (magic != std::array<uint8_t, 4>{'W', 'C', 'M', '1'}) {
        throw std::runtime_error("Invalid WCM1 handshake");
    }
    say("phone: connected");

    // The reader thread drains the socket as fast as the phone sends, so a slow decoder never stalls
    // the TCP stream. The queue below is where the picture delay is bounded.
    Shared shared;
    std::stop_source readerStop;
    std::stop_callback forwardStop(stop, [&] {
        readerStop.request_stop();
        shared.ready.notify_all();
    });
    std::jthread reader([&] {
        try {
            const std::stop_token token = readerStop.get_token();
            std::vector<uint8_t> payload;
            while (!token.stop_requested()) {
                std::array<uint8_t, 13> header{};
                readExactly(socket.handle, header, token);
                const auto fields = std::span(header);
                const auto length = bigEndian(fields.first<4>());
                if (!length || length > maxPayload) throw std::runtime_error("Invalid WCM1 packet length");
                const uint8_t flags = header[4];
                const auto pts = std::bit_cast<int64_t>(bigEndian(fields.subspan<5>()));
                payload.resize(static_cast<size_t>(length));
                readExactly(socket.handle, payload, token);

                std::lock_guard lock(shared.mutex);
                if (flags & configFlag) {
                    shared.config = payload;
                    ++shared.configGeneration;
                    continue;
                }
                if (pts > std::numeric_limits<int64_t>::max() / 10 ||
                    pts < std::numeric_limits<int64_t>::min() / 10) {
                    throw std::runtime_error("Invalid WCM1 timestamp");
                }
                shared.queue.push_back({payload, pts, (flags & keyframeFlag) != 0, shared.configGeneration});

                if (shared.queue.size() > options.maxQueuedPackets) {
                    // The decoder is behind. Resume from the newest keyframe already queued, if any.
                    size_t newestKey = 0;
                    for (size_t i = shared.queue.size(); i-- > 1;) {
                        if (shared.queue[i].key) { newestKey = i; break; }
                    }
                    if (newestKey > 0) {
                        shared.queue.erase(shared.queue.begin(), shared.queue.begin() + static_cast<std::ptrdiff_t>(newestKey));
                        shared.skipped += newestKey;
                        say("decoder behind: skipped " + std::to_string(newestKey) + " packets to the newest keyframe");
                    } else if (shared.queue.size() > options.hardQueueLimit) {
                        shared.skipped += shared.queue.size();
                        shared.queue.clear();
                        shared.needKeyframe = true;
                        say("decoder far behind: dropped the queue and waiting for a keyframe");
                    }
                }
                shared.ready.notify_one();
            }
        } catch (...) {
            std::lock_guard lock(shared.mutex);
            shared.error = std::current_exception();
        }
        {
            std::lock_guard lock(shared.mutex);
            shared.finished = true;
        }
        shared.ready.notify_all();
    });
    struct Stop {
        std::stop_source& source;
        std::jthread& thread;
        ~Stop() {
            source.request_stop();
            if (thread.joinable()) thread.join();
        }
    } stopReader{readerStop, reader};

    DecoderMode mode = resolveMode(options.decoder);
    std::optional<Decoder> decoder;
    std::vector<uint8_t> config;
    uint64_t appliedGeneration = std::numeric_limits<uint64_t>::max();
    bool waitingForKeyframe = true;
    bool softwareFromNowOn = mode == DecoderMode::Software;
    auto makeDecoder = [&] {
        if (!softwareFromNowOn) {
            std::string why;
            try {
                decoder.emplace(true, why, mode == DecoderMode::Hardware);
                say("decoder: GPU (D3D11/DXVA)");
                return;
            } catch (const std::exception& error) {
                if (mode == DecoderMode::Hardware) throw;
                hardwareBroken = true;
                softwareFromNowOn = true;
                say(std::string("decoder: GPU unavailable (") + error.what() + "), using software");
            }
        }
        std::string unused;
        decoder.emplace(false, unused);
        say("decoder: software");
    };

    for (;;) {
        Packet packet;
        {
            std::unique_lock lock(shared.mutex);
            shared.ready.wait(lock, stop, [&] { return !shared.queue.empty() || shared.finished; });
            if (stop.stop_requested()) return;
            if (shared.queue.empty()) {
                if (shared.error) std::rethrow_exception(shared.error);
                return;
            }
            packet = std::move(shared.queue.front());
            shared.queue.pop_front();
            if (shared.needKeyframe) {
                shared.needKeyframe = false;
                waitingForKeyframe = true;
            }
            if (packet.configGeneration != appliedGeneration) {
                // A new encoder session (config) starts: resync on the next keyframe.
                config = shared.config;
                appliedGeneration = packet.configGeneration;
                waitingForKeyframe = true;
            }
        }
        if (waitingForKeyframe && !packet.key) continue;

        std::span<const uint8_t> prefix;
        if (waitingForKeyframe) {
            decoder.reset();
            makeDecoder();
            prefix = config;
            waitingForKeyframe = false;
        }
        try {
            if (!decoder->submit(packet.data, prefix, packet.pts * 10, packet.key, onFrame)) return;
        } catch (const std::exception& error) {
            // A GPU decoder that fails before producing anything is not going to work on this machine.
            if (decoder->hardware() && decoder->framesDecoded() == 0 && mode != DecoderMode::Hardware) {
                hardwareBroken = true;
                softwareFromNowOn = true;
                say(std::string("decoder: GPU failed (") + error.what() + "), switching to software");
                decoder.reset();
                waitingForKeyframe = true;
                appliedGeneration = std::numeric_limits<uint64_t>::max();  // re-read the config
                continue;
            }
            throw;
        }
    }
}

}
