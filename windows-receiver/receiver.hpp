#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <stop_token>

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

// Connects to the local ADB forward. A false callback result ends the session.
void receiveFrames(uint16_t port, std::stop_token stop, const FrameCallback& onFrame);

}
