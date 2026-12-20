#include "receiver.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <deque>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace std::chrono_literals;
constexpr UINT updateMessage = WM_APP + 1;
constexpr wchar_t windowClass[] = L"AndroidWebcamPreview";

struct Picture {
    std::vector<uint32_t> pixels;
    unsigned width;
    unsigned height;
    unsigned fps;
};

class FrameRate {
public:
    unsigned add(const webcam::Nv12Frame& frame) {
        const auto pts = frame.pts100ns;
        if (width_ != frame.width || height_ != frame.height ||
            (!times_.empty() && (pts < times_.back() ||
                                static_cast<uint64_t>(pts) - static_cast<uint64_t>(times_.back()) > 20000000))) {
            times_.clear();
            width_ = frame.width;
            height_ = frame.height;
        }
        if (times_.empty() || pts > times_.back()) times_.push_back(pts);
        while (times_.size() > 2 && pts - times_.front() > 10000000) times_.pop_front();
        if (times_.size() < 5 || pts - times_.front() < 2500000) return 0;
        return static_cast<unsigned>(std::lround((times_.size() - 1) * 10000000.0 / (pts - times_.front())));
    }

private:
    unsigned width_ = 0;
    unsigned height_ = 0;
    std::deque<int64_t> times_;
};

Picture convert(const webcam::Nv12Frame& frame, unsigned fps) {
    Picture picture{std::vector<uint32_t>(static_cast<size_t>(frame.width) * frame.height),
                    frame.width, frame.height, fps};
    const int yScale = frame.fullRange ? 256 : 298;
    const int yOffset = frame.fullRange ? 0 : 16;
    const int rv = frame.bt709 ? (frame.fullRange ? 403 : 459) : (frame.fullRange ? 359 : 409);
    const int gu = frame.bt709 ? (frame.fullRange ? 48 : 55) : (frame.fullRange ? 88 : 100);
    const int gv = frame.bt709 ? (frame.fullRange ? 120 : 136) : (frame.fullRange ? 183 : 208);
    const int bu = frame.bt709 ? (frame.fullRange ? 475 : 541) : (frame.fullRange ? 454 : 516);
    const auto channel = [](int v) { return static_cast<uint32_t>(std::clamp((v + 128) >> 8, 0, 255)); };
    for (unsigned y = 0; y < frame.height; ++y) {
        const auto* luma = frame.luma + y * frame.stride;
        const auto* chroma = frame.chroma + (y / 2) * frame.stride;
        auto* pixel = picture.pixels.data() + static_cast<size_t>(y) * frame.width;
        for (unsigned x = 0; x < frame.width; x += 2) {
            const int u = chroma[x] - 128;
            const int v = chroma[x + 1] - 128;
            const int red = rv * v;
            const int green = -gu * u - gv * v;
            const int blue = bu * u;
            const auto rgb = [&](unsigned column) {
                const int brightness = (luma[column] - yOffset) * yScale;
                return (channel(brightness + red) << 16) | (channel(brightness + green) << 8) |
                       channel(brightness + blue);
            };
            pixel[x] = rgb(x);
            if (x + 1 < frame.width) pixel[x + 1] = rgb(x + 1);
        }
    }
    return picture;
}

std::wstring title(uint16_t port, const Picture* picture) {
    std::wstring result = L"Webcam Android \u00b7 127.0.0.1:" + std::to_wstring(port) + L" \u00b7 ";
    if (!picture) return result + L"aguardando v\u00eddeo";
    return result + std::to_wstring(picture->width) + L"x" + std::to_wstring(picture->height) +
           L" \u00b7 " + (picture->fps ? std::to_wstring(picture->fps) : L"--") + L" fps";
}

struct Preview {
    uint16_t port;
    HWND window = nullptr;
    std::mutex mutex;
    std::shared_ptr<const Picture> latest;
    std::atomic<bool> updateQueued{false};

    void publish(std::shared_ptr<const Picture> picture) {
        {
            const std::lock_guard lock(mutex);
            latest = std::move(picture);
        }
        if (!updateQueued.exchange(true) && !PostMessageW(window, updateMessage, 0, 0)) {
            updateQueued = false;
        }
    }

    std::shared_ptr<const Picture> snapshot() {
        const std::lock_guard lock(mutex);
        return latest;
    }

    void receive(std::stop_token stop) {
        std::string lastError;
        while (!stop.stop_requested()) {
            FrameRate fps;
            try {
                webcam::receiveFrames(port, stop, [&](const webcam::Nv12Frame& frame) {
                    if (stop.stop_requested()) return false;
                    lastError.clear();
                    publish(std::make_shared<Picture>(convert(frame, fps.add(frame))));
                    return true;
                });
            } catch (const std::exception& error) {
                if (stop.stop_requested()) break;
                if (error.what() != lastError) {
                    lastError = error.what();
                    std::fprintf(stderr, "%s; retrying\n", lastError.c_str());
                }
                publish(nullptr);
                for (int i = 0; i < 10 && !stop.stop_requested(); ++i) {
                    std::this_thread::sleep_for(100ms);
                }
            }
        }
    }
};

void paint(HWND window, const Picture* picture) {
    PAINTSTRUCT paintInfo{};
    const HDC dc = BeginPaint(window, &paintInfo);
    RECT rect{};
    GetClientRect(window, &rect);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    if (picture && rect.right > 0 && rect.bottom > 0) {
        const double scale = std::min(static_cast<double>(rect.right) / picture->width,
                                      static_cast<double>(rect.bottom) / picture->height);
        const int width = static_cast<int>(picture->width * scale);
        const int height = static_cast<int>(picture->height * scale);
        BITMAPINFO bitmap{};
        bitmap.bmiHeader.biSize = sizeof(bitmap.bmiHeader);
        bitmap.bmiHeader.biWidth = static_cast<LONG>(picture->width);
        bitmap.bmiHeader.biHeight = -static_cast<LONG>(picture->height);
        bitmap.bmiHeader.biPlanes = 1;
        bitmap.bmiHeader.biBitCount = 32;
        bitmap.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, (rect.right - width) / 2, (rect.bottom - height) / 2, width, height,
                      0, 0, static_cast<int>(picture->width), static_cast<int>(picture->height),
                      picture->pixels.data(), &bitmap, DIB_RGB_COLORS, SRCCOPY);
    }
    EndPaint(window, &paintInfo);
}

LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* preview = reinterpret_cast<Preview*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    switch (message) {
    case updateMessage: {
        preview->updateQueued = false;
        const auto picture = preview->snapshot();
        const auto caption = title(preview->port, picture.get());
        wchar_t current[128]{};
        GetWindowTextW(window, current, static_cast<int>(std::size(current)));
        if (caption != current) SetWindowTextW(window, caption.c_str());
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    }
    case WM_PAINT: {
        const auto picture = preview->snapshot();
        paint(window, picture.get());
        return 0;
    }
    case WM_SIZE:
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window, message, wParam, lParam);
    }
}

int showPreview(uint16_t port) {
    Preview preview{};
    preview.port = port;
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW cls{};
    cls.lpfnWndProc = windowProc;
    cls.hInstance = instance;
    cls.lpszClassName = windowClass;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&cls)) throw std::runtime_error("Cannot register preview window");
    preview.window = CreateWindowExW(0, windowClass, title(port, nullptr).c_str(), WS_OVERLAPPEDWINDOW,
                                    CW_USEDEFAULT, CW_USEDEFAULT, 960, 600, nullptr, nullptr, instance,
                                    &preview);
    if (!preview.window) throw std::runtime_error("Cannot create preview window");
    ShowWindow(preview.window, SW_SHOW);
    std::jthread worker([&](std::stop_token stop) { preview.receive(stop); });
    MSG message{};
    BOOL result;
    while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return result < 0 ? 1 : 0;
}

int probe(uint16_t port, unsigned limit) {
    unsigned frames = 0;
    unsigned lastWidth = 0, lastHeight = 0;
    FrameRate fps;
    webcam::receiveFrames(port, {}, [&](const webcam::Nv12Frame& frame) {
        const auto picture = convert(frame, fps.add(frame));
        if (picture.width != lastWidth || picture.height != lastHeight || frames + 1 == limit) {
            const auto rate = picture.fps ? std::to_string(picture.fps) : "--";
            std::printf("Frame %u: %ux%u | %s fps | center RGB %06X\n", frames + 1, picture.width,
                        picture.height, rate.c_str(),
                        picture.pixels[static_cast<size_t>(picture.height / 2) * picture.width + picture.width / 2]);
            lastWidth = picture.width;
            lastHeight = picture.height;
        }
        return ++frames < limit;
    });
    std::printf("Decoded %u frames\n", frames);
    return frames == limit ? 0 : 1;
}

unsigned parseUnsigned(const char* parameter) {
    const std::string text(parameter);
    unsigned result = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), result);
    if (error != std::errc{} || end != text.data() + text.size() || !result) {
        throw std::runtime_error("Expected a positive integer");
    }
    return result;
}

}

int main(int argc, char** argv) {
    try {
        unsigned port = 9000;
        unsigned frames = 0;
        for (int i = 1; i < argc; ++i) {
            const std::string option(argv[i]);
            if (option == "--port" && i + 1 < argc) port = parseUnsigned(argv[++i]);
            else if (option == "--probe" && i + 1 < argc) frames = parseUnsigned(argv[++i]);
            else throw std::runtime_error("Usage: webcam-android.exe [--port PORT] [--probe FRAMES]");
        }
        if (port > 65535) throw std::runtime_error("Port must be between 1 and 65535");
        return frames ? probe(static_cast<uint16_t>(port), frames) : showPreview(static_cast<uint16_t>(port));
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
