#include "receiver.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wmcodecdsp.h>
#include <wrl/client.h>

#include <array>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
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

class Decoder {
public:
    Decoder() {
        check(CoCreateInstance(CLSID_CMSH264DecoderMFT, nullptr, CLSCTX_INPROC_SERVER,
                               IID_PPV_ARGS(&transform_)), "Create H.264 decoder");
        ComPtr<IMFAttributes> attributes;
        if (SUCCEEDED(transform_->GetAttributes(&attributes))) {
            attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
        }
        ComPtr<IMFMediaType> type;
        check(MFCreateMediaType(&type), "Create H.264 media type");
        check(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), "Set video major type");
        check(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264), "Set H.264 subtype");
        check(transform_->SetInputType(0, type.Get(), 0), "Set H.264 input type");
        selectOutput();
        check(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0), "Begin decoding");
        check(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0), "Start decoding");
    }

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
            if (data.pSample && data.dwStatus != MFT_OUTPUT_DATA_BUFFER_NO_SAMPLE &&
                !deliver(data.pSample, onFrame)) return false;
        }
    }

    bool deliver(IMFSample* sample, const FrameCallback& onFrame) {
        UINT32 width = 0, height = 0;
        check(MFGetAttributeSize(outputType_.Get(), MF_MT_FRAME_SIZE, &width, &height), "Get frame size");
        if (!width || !height || width > 8192 || height > 8192) {
            throw std::runtime_error("Invalid NV12 frame dimensions");
        }
        UINT32 stride = (width + 1) & ~1u;
        outputType_->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride);
        if (stride < width || stride > 32768 || stride % 2) {
            throw std::runtime_error("Invalid NV12 stride");
        }
        UINT32 nominal = MFNominalRange_Unknown;
        UINT32 matrix = MFVideoTransferMatrix_Unknown;
        outputType_->GetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, &nominal);
        outputType_->GetUINT32(MF_MT_YUV_MATRIX, &matrix);

        unsigned left = 0, top = 0, visibleWidth = width, visibleHeight = height;
        MFVideoArea aperture{};
        if (SUCCEEDED(outputType_->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE,
                                           reinterpret_cast<UINT8*>(&aperture), sizeof(aperture), nullptr)) ||
            SUCCEEDED(outputType_->GetBlob(MF_MT_GEOMETRIC_APERTURE,
                                           reinterpret_cast<UINT8*>(&aperture), sizeof(aperture), nullptr))) {
            const auto x = aperture.OffsetX.value;
            const auto y = aperture.OffsetY.value;
            if (x >= 0 && y >= 0 && x % 2 == 0 && y % 2 == 0 &&
                aperture.Area.cx > 0 && aperture.Area.cy > 0 &&
                static_cast<unsigned>(x) <= width && static_cast<unsigned>(y) <= height &&
                static_cast<unsigned>(aperture.Area.cx) <= width - x &&
                static_cast<unsigned>(aperture.Area.cy) <= height - y) {
                left = x;
                top = y;
                visibleWidth = aperture.Area.cx;
                visibleHeight = aperture.Area.cy;
            }
        }

        LONGLONG pts = 0;
        check(sample->GetSampleTime(&pts), "Get decoded timestamp");
        ComPtr<IMFMediaBuffer> buffer;
        check(sample->ConvertToContiguousBuffer(&buffer), "Get NV12 buffer");
        LockedBuffer lock(buffer.Get());
        const size_t lumaBytes = static_cast<size_t>(stride) * height;
        const size_t chromaBytes = static_cast<size_t>(stride) * ((height + 1) / 2);
        if (lock.length < lumaBytes + chromaBytes) throw std::runtime_error("Incomplete NV12 buffer");
        const auto* luma = lock.bytes + static_cast<size_t>(stride) * top + left;
        const auto* chroma = lock.bytes + lumaBytes + static_cast<size_t>(stride) * (top / 2) + left;
        return onFrame({luma, chroma, stride, visibleWidth, visibleHeight, pts,
                        nominal == MFNominalRange_0_255,
                        matrix == MFVideoTransferMatrix_BT709 ||
                        (matrix == MFVideoTransferMatrix_Unknown && visibleHeight >= 720)});
    }

    ComPtr<IMFTransform> transform_;
    ComPtr<IMFMediaType> outputType_;
    ComPtr<IMFMediaBuffer> outputBuffer_;
    MFT_OUTPUT_STREAM_INFO outputInfo_{};
};

}

void receiveFrames(uint16_t port, std::stop_token stop, const FrameCallback& onFrame) {
    Runtime runtime;
    Socket socket;
    connectLocal(socket.handle, port, stop);

    std::array<uint8_t, 4> magic{};
    readExactly(socket.handle, magic, stop);
    if (magic != std::array<uint8_t, 4>{'W', 'C', 'M', '1'}) {
        throw std::runtime_error("Invalid WCM1 handshake");
    }

    std::optional<Decoder> decoder;
    std::vector<uint8_t> config;
    std::vector<uint8_t> payload;
    bool waitingForKeyframe = true;
    while (!stop.stop_requested()) {
        std::array<uint8_t, 13> header{};
        readExactly(socket.handle, header, stop);
        const auto fields = std::span(header);
        const auto length = bigEndian(fields.first<4>());
        if (!length || length > maxPayload) throw std::runtime_error("Invalid WCM1 packet length");
        const uint8_t flags = header[4];
        const auto pts = std::bit_cast<int64_t>(bigEndian(fields.subspan<5>()));
        payload.resize(static_cast<size_t>(length));
        readExactly(socket.handle, payload, stop);

        if (flags & configFlag) {
            config.swap(payload);
            waitingForKeyframe = true;
            continue;
        }
        const bool keyframe = (flags & keyframeFlag) != 0;
        if (waitingForKeyframe && !keyframe) continue;
        if (pts > std::numeric_limits<int64_t>::max() / 10 ||
            pts < std::numeric_limits<int64_t>::min() / 10) {
            throw std::runtime_error("Invalid WCM1 timestamp");
        }
        std::span<const uint8_t> prefix;
        if (waitingForKeyframe) {
            decoder.emplace();
            prefix = config;
            waitingForKeyframe = false;
        }
        if (!decoder->submit(payload, prefix, pts * 10, keyframe, onFrame)) return;
    }
}

}
