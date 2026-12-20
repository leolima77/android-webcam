#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <stop_token>
#include <string>

namespace webcam {

// The planes are borrowed for the duration of the callback.
struct Nv12Frame {
    const uint8_t* luma;
    const uint8_t* chroma;
    size_t stride;
    unsigned width;
    unsigned height;
    int64_t pts100ns;
    bool fullRange;
    bool bt709;
};

using FrameCallback = std::function<bool(const Nv12Frame&)>;

enum class DecoderMode {
    Auto,      // GPU (D3D11/DXVA) when it works, otherwise software
    Software,  // Microsoft software H.264 decoder only
    Hardware,  // GPU only; no software fallback
};

struct ReceiveOptions {
    DecoderMode decoder = DecoderMode::Auto;
    // Packets are read from the socket on their own thread so a slow decoder cannot back up the TCP
    // stream. When more than this many wait for the decoder, it skips ahead to the newest keyframe
    // in the queue, which bounds the picture delay (the encoder sends a keyframe every second).
    size_t maxQueuedPackets = 8;
    // Safety valve: with this many queued and no keyframe among them, drop everything and wait for one.
    size_t hardQueueLimit = 90;
    // Optional diagnostics (decoder in use, packets skipped, connection events). May be called from
    // any thread.
    std::function<void(const std::string&)> log;
};

// Connects to the local ADB forward and delivers decoded frames. A false callback result ends the
// session. The environment variable WEBCAM_DECODER or the HKLM\SOFTWARE\AndroidWebcam "Decoder"
// string value (auto, software or hardware) overrides options.decoder.
void receiveFrames(uint16_t port, std::stop_token stop, const FrameCallback& onFrame,
                   const ReceiveOptions& options = {});

}
