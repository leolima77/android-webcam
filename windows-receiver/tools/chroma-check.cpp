// Checks that the GPU decoder and the software decoder produce the same NV12 picture.
//
// Why: receiver.cpp reads the GPU decoder's texture assuming the chroma plane starts at
// RowPitch * texture height. That was confirmed on Intel only. If a driver lays the texture out
// differently the colours come out wrong with no error and no fallback. This tool encodes a synthetic
// 1280x720 picture with the Microsoft H.264 encoder, serves it over a loopback WCM1 connection,
// decodes it once in software and once on the GPU, and compares both with each other and with the
// colours that were encoded. 720 is not a multiple of 16, so a driver that pads the texture height
// would expose a wrong chroma offset. The Intel Iris Xe here does not pad (texture 1280x720, row pitch
// 1280, measured), so on this machine the padded case is NOT exercised; the check was shown to fail
// when the chroma offset is deliberately wrong (+16 rows: chroma difference 219).
//
// Run: build\chroma-check.exe      Exit code 0 = match, 1 = mismatch, 2 = could not run.
// Only the GPU of the machine it runs on is checked; a pass says nothing about other adapters.
#include "../receiver.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wmcodecdsp.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

constexpr unsigned kWidth = 1280;
constexpr unsigned kHeight = 720;
constexpr int kFrames = 12;
constexpr int kCompareIndex = 8;  // decoded frame (0-based) that is compared
constexpr uint16_t kPort = 19037;

void check(HRESULT hr, const char* what) {
    if (FAILED(hr)) {
        char text[96];
        std::snprintf(text, sizeof(text), "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr));
        throw std::runtime_error(text);
    }
}

struct Colour { uint8_t y, u, v; };
// Top-left, top-right, bottom-left, bottom-right.
constexpr Colour kQuadrant[4] = {{120, 90, 200}, {170, 60, 100}, {60, 220, 110}, {200, 128, 128}};

Colour quadrantAt(unsigned x, unsigned y) {
    return kQuadrant[(y >= kHeight / 2 ? 2 : 0) + (x >= kWidth / 2 ? 1 : 0)];
}

std::vector<uint8_t> makeInputFrame() {
    std::vector<uint8_t> nv12(kWidth * kHeight * 3 / 2);
    for (unsigned y = 0; y < kHeight; ++y)
        for (unsigned x = 0; x < kWidth; ++x) nv12[y * kWidth + x] = quadrantAt(x, y).y;
    uint8_t* chroma = nv12.data() + kWidth * kHeight;
    for (unsigned y = 0; y < kHeight / 2; ++y)
        for (unsigned x = 0; x < kWidth / 2; ++x) {
            const Colour c = quadrantAt(x * 2, y * 2);
            chroma[y * kWidth + x * 2] = c.u;
            chroma[y * kWidth + x * 2 + 1] = c.v;
        }
    return nv12;
}

struct EncodedPacket { std::vector<uint8_t> data; bool key; int64_t ptsUs; };

std::vector<EncodedPacket> encode() {
    ComPtr<IMFTransform> encoder;
    check(CoCreateInstance(CLSID_CMSH264EncoderMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&encoder)),
          "create H.264 encoder");
    ComPtr<IMFMediaType> out;
    check(MFCreateMediaType(&out), "output type");
    out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    out->SetUINT32(MF_MT_AVG_BITRATE, 6'000'000);
    MFSetAttributeSize(out.Get(), MF_MT_FRAME_SIZE, kWidth, kHeight);
    MFSetAttributeRatio(out.Get(), MF_MT_FRAME_RATE, 30, 1);
    MFSetAttributeRatio(out.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    out->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    out->SetUINT32(MF_MT_MPEG2_PROFILE, 66);  // baseline: no B-frames, so output order = input order
    check(encoder->SetOutputType(0, out.Get(), 0), "set encoder output type");
    ComPtr<IMFMediaType> in;
    check(MFCreateMediaType(&in), "input type");
    in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    MFSetAttributeSize(in.Get(), MF_MT_FRAME_SIZE, kWidth, kHeight);
    MFSetAttributeRatio(in.Get(), MF_MT_FRAME_RATE, 30, 1);
    MFSetAttributeRatio(in.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    check(encoder->SetInputType(0, in.Get(), 0), "set encoder input type");
    encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

    MFT_OUTPUT_STREAM_INFO info{};
    check(encoder->GetOutputStreamInfo(0, &info), "encoder stream info");
    const bool provides = (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;

    std::vector<EncodedPacket> packets;
    const auto drain = [&] {
        for (;;) {
            MFT_OUTPUT_DATA_BUFFER buffer{};
            ComPtr<IMFSample> own;
            if (!provides) {
                ComPtr<IMFMediaBuffer> media;
                check(MFCreateMemoryBuffer(std::max<DWORD>(info.cbSize, 1 << 20), &media), "output buffer");
                check(MFCreateSample(&own), "output sample");
                own->AddBuffer(media.Get());
                buffer.pSample = own.Get();
            }
            DWORD status = 0;
            const HRESULT hr = encoder->ProcessOutput(0, 1, &buffer, &status);
            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) return;
            check(hr, "encoder ProcessOutput");
            ComPtr<IMFSample> sample;
            if (provides) sample.Attach(buffer.pSample);  // the encoder allocated it; otherwise it is ours
            else sample = own;
            if (buffer.pEvents) buffer.pEvents->Release();
            ComPtr<IMFMediaBuffer> flat;
            check(sample->ConvertToContiguousBuffer(&flat), "flatten output");
            BYTE* bytes = nullptr;
            DWORD length = 0;
            check(flat->Lock(&bytes, nullptr, &length), "lock output");
            EncodedPacket packet;
            packet.data.assign(bytes, bytes + length);
            flat->Unlock();
            UINT32 clean = 0;
            packet.key = SUCCEEDED(sample->GetUINT32(MFSampleExtension_CleanPoint, &clean)) && clean;
            LONGLONG time = 0;
            sample->GetSampleTime(&time);
            packet.ptsUs = time / 10;
            packets.push_back(std::move(packet));
        }
    };

    const std::vector<uint8_t> frame = makeInputFrame();
    for (int i = 0; i < kFrames; ++i) {
        ComPtr<IMFMediaBuffer> media;
        check(MFCreateMemoryBuffer(static_cast<DWORD>(frame.size()), &media), "input buffer");
        BYTE* bytes = nullptr;
        check(media->Lock(&bytes, nullptr, nullptr), "lock input");
        std::memcpy(bytes, frame.data(), frame.size());
        media->Unlock();
        media->SetCurrentLength(static_cast<DWORD>(frame.size()));
        ComPtr<IMFSample> sample;
        check(MFCreateSample(&sample), "input sample");
        sample->AddBuffer(media.Get());
        sample->SetSampleTime(static_cast<LONGLONG>(i) * 333333);
        sample->SetSampleDuration(333333);
        check(encoder->ProcessInput(0, sample.Get(), 0), "encoder ProcessInput");
        drain();
    }
    encoder->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
    drain();
    return packets;
}

void sendAll(SOCKET s, const void* data, size_t size) {
    const char* p = static_cast<const char*>(data);
    while (size) {
        const int n = send(s, p, static_cast<int>(std::min<size_t>(size, 1 << 20)), 0);
        if (n <= 0) return;
        p += n;
        size -= static_cast<size_t>(n);
    }
}

// Serves the packets once to the first client, then waits until told to stop.
void serve(SOCKET listener, const std::vector<EncodedPacket>& packets, std::atomic<bool>& done) {
    const SOCKET client = accept(listener, nullptr, nullptr);
    if (client == INVALID_SOCKET) return;
    sendAll(client, "WCM1", 4);
    for (const auto& packet : packets) {
        uint8_t header[13];
        const uint32_t length = static_cast<uint32_t>(packet.data.size());
        for (int i = 0; i < 4; ++i) header[i] = static_cast<uint8_t>(length >> (24 - 8 * i));
        header[4] = packet.key ? 1 : 0;
        for (int i = 0; i < 8; ++i) header[5 + i] = static_cast<uint8_t>(static_cast<uint64_t>(packet.ptsUs) >> (56 - 8 * i));
        sendAll(client, header, sizeof(header));
        sendAll(client, packet.data.data(), packet.data.size());
    }
    while (!done) Sleep(20);
    closesocket(client);
}

struct Picture {
    unsigned width = 0, height = 0;
    std::vector<uint8_t> luma, chroma;  // tightly packed
};

bool decode(const char* mode, const std::vector<EncodedPacket>& packets, Picture& picture, std::string& note) {
    SetEnvironmentVariableA("WEBCAM_DECODER", mode);
    const SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    BOOL reuse = TRUE;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(kPort);
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    if (bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || listen(listener, 1) != 0) {
        closesocket(listener);
        note = "cannot listen on the loopback test port";
        return false;
    }
    std::atomic<bool> done{false};
    std::thread server([&] { serve(listener, packets, done); });
    int seen = 0;
    bool got = false;
    std::string decoder;
    webcam::ReceiveOptions options;
    options.log = [&](const std::string& text) { if (text.rfind("decoder:", 0) == 0) decoder = text; };
    std::stop_source stop;
    std::jthread watchdog([&] {  // never hang: give up after 20 s
        for (int i = 0; i < 400 && !done; ++i) Sleep(50);
        stop.request_stop();
    });
    try {
        webcam::receiveFrames(kPort, stop.get_token(), [&](const webcam::Nv12Frame& frame) {
            if (seen++ < kCompareIndex) return true;
            picture.width = frame.width;
            picture.height = frame.height;
            picture.luma.resize(static_cast<size_t>(frame.width) * frame.height);
            picture.chroma.resize(static_cast<size_t>(frame.width) * frame.height / 2);
            for (unsigned y = 0; y < frame.height; ++y)
                std::memcpy(&picture.luma[static_cast<size_t>(y) * frame.width], frame.luma + y * frame.stride, frame.width);
            for (unsigned y = 0; y < frame.height / 2; ++y)
                std::memcpy(&picture.chroma[static_cast<size_t>(y) * frame.width], frame.chroma + y * frame.stride, frame.width);
            got = true;
            return false;
        }, options);
    } catch (const std::exception& error) {
        note = error.what();
    }
    done = true;
    stop.request_stop();
    closesocket(listener);
    server.join();
    std::printf("  %-8s -> %s\n", mode, decoder.empty() ? "(no decoder log)" : decoder.c_str());
    if (!got && note.empty()) note = "no frame was decoded";
    return got;
}

}  // namespace

int main() {
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION);
    int result = 2;
    try {
        const auto packets = encode();
        size_t keys = 0;
        for (const auto& p : packets) keys += p.key;
        std::printf("encoded %zu packets (%zu key) for %ux%u\n", packets.size(), keys, kWidth, kHeight);
        if (packets.size() <= static_cast<size_t>(kCompareIndex) || !keys) throw std::runtime_error("encoder produced too few packets");

        Picture software, hardware;
        std::string note;
        std::printf("decoding\n");
        if (!decode("software", packets, software, note)) throw std::runtime_error("software decode: " + note);
        note.clear();
        if (!decode("hardware", packets, hardware, note)) throw std::runtime_error("hardware decode: " + note);

        if (software.width != hardware.width || software.height != hardware.height)
            throw std::runtime_error("decoded sizes differ");
        std::printf("decoded size %ux%u\n", hardware.width, hardware.height);

        const auto maxDiff = [](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
            int worst = 0;
            for (size_t i = 0; i < a.size() && i < b.size(); ++i) worst = std::max(worst, std::abs(int(a[i]) - int(b[i])));
            return worst;
        };
        const int lumaDiff = maxDiff(software.luma, hardware.luma);
        const int chromaDiff = maxDiff(software.chroma, hardware.chroma);
        std::printf("software vs GPU: max luma difference %d, max chroma difference %d\n", lumaDiff, chromaDiff);

        int worstColour = 0;
        for (int q = 0; q < 4; ++q) {  // sample the middle of each quadrant for both decoders
            const unsigned x = (q % 2) * kWidth / 2 + kWidth / 4;
            const unsigned y = (q / 2) * kHeight / 2 + kHeight / 4;
            for (const Picture* p : {&software, &hardware}) {
                const size_t c = static_cast<size_t>(y / 2) * p->width + (x / 2) * 2;
                worstColour = std::max({worstColour, std::abs(int(p->luma[y * p->width + x]) - kQuadrant[q].y),
                                        std::abs(int(p->chroma[c]) - kQuadrant[q].u),
                                        std::abs(int(p->chroma[c + 1]) - kQuadrant[q].v)});
            }
        }
        std::printf("worst difference from the encoded colours (quadrant centres, both decoders): %d\n", worstColour);
        const bool ok = lumaDiff <= 2 && chromaDiff <= 2 && worstColour <= 8;
        std::printf("%s\n", ok ? "PASS: the GPU picture matches the software picture on this machine"
                               : "FAIL: the GPU picture differs; do not use the GPU path on this adapter");
        result = ok ? 0 : 1;
    } catch (const std::exception& error) {
        std::printf("could not run: %s\n", error.what());
    }
    MFShutdown();
    CoUninitialize();
    WSACleanup();
    return result;
}
