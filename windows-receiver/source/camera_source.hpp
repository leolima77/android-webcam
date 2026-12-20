#pragma once

#include <guiddef.h>

namespace webcam::source {

// CLSID of the product Media Foundation source. It is distinct from the SimpleMediaSource sample.
// The source is not registered yet: registration belongs to phase 3 and needs authorization.
inline constexpr GUID kSourceClsid = {0xa3f1c2d4, 0x7b6e, 0x4f09, {0x8c, 0x2a, 0x51, 0xd9, 0xe4, 0xb7, 0xf0, 0x63}};

// Fixed NV12 format for phase 2. Synthetic frames only; the Android stream is not connected yet.
inline constexpr unsigned kWidth = 1280;
inline constexpr unsigned kHeight = 720;
inline constexpr unsigned kFps = 30;

}
