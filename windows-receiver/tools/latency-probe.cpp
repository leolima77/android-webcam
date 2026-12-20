// Measures how well this machine keeps up with the phone's stream, using the same receiver code as the
// preview and the camera. Close every app that uses the camera first and wait about 10 seconds: the
// phone serves one client at a time, and a new client replaces the old one, so the Frame Server (which holds
// the phone while any app has the camera open, and for 8 seconds after the last one closes) would cut this
// off after about 30 frames ("WCM1 connection closed").
//
//   latency-probe.exe [frames] [--slow-ms N] [--queue N]
//
// Every two seconds it prints the wall clock, the stream's own clock, their difference (drift) and the
// CPU used by this whole process. Drift staying near zero means the PC keeps up; drift growing means the
// picture delay is growing by that much per second.
//   --slow-ms N  sleeps N ms per frame to imitate a slow consumer (for testing the bounded queue)
//   --queue N    packets allowed to wait for the decoder before skipping to a keyframe (0 = unbounded)
// The decoder can be forced with the WEBCAM_DECODER environment variable (auto, software, hardware).
#include "../receiver.hpp"

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stop_token>
#include <string>

namespace {

using Clock = std::chrono::steady_clock;

double processCpuSeconds() {
    FILETIME created, exited, kernel, user;
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    const auto seconds = [](const FILETIME& f) {
        return static_cast<double>((static_cast<unsigned long long>(f.dwHighDateTime) << 32) | f.dwLowDateTime) / 1e7;
    };
    return seconds(kernel) + seconds(user);
}

}  // namespace

int main(int argc, char** argv) {
    unsigned total = 300;
    unsigned slowMs = 0;
    long queue = -1;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--slow-ms") == 0 && i + 1 < argc) slowMs = static_cast<unsigned>(std::atoi(argv[++i]));
        else if (std::strcmp(argv[i], "--queue") == 0 && i + 1 < argc) queue = std::atol(argv[++i]);
        else total = static_cast<unsigned>(std::atoi(argv[i]));
    }

    webcam::ReceiveOptions options;
    options.log = [](const std::string& text) { std::printf("  [log] %s\n", text.c_str()); std::fflush(stdout); };
    if (queue == 0) {
        options.maxQueuedPackets = 1'000'000;
        options.hardQueueLimit = 1'000'000;
    } else if (queue > 0) {
        options.maxQueuedPackets = static_cast<size_t>(queue);
    }

    std::stop_source stop;
    unsigned frames = 0;
    unsigned width = 0, height = 0;
    Clock::time_point wallStart;
    long long firstPts = 0;
    double cpuStart = 0;
    double lastReport = 0;
    std::printf("%6s %8s %8s %8s %8s %6s\n", "frame", "wall_s", "video_s", "drift_s", "cpu_s", "cpu%");
    try {
        webcam::receiveFrames(9000, stop.get_token(), [&](const webcam::Nv12Frame& frame) {
            if (frames == 0) {
                wallStart = Clock::now();
                firstPts = frame.pts100ns;
                cpuStart = processCpuSeconds();
                width = frame.width;
                height = frame.height;
            }
            ++frames;
            if (slowMs) Sleep(slowMs);
            const double wall = std::chrono::duration<double>(Clock::now() - wallStart).count();
            const double video = static_cast<double>(frame.pts100ns - firstPts) / 1e7;
            const double cpu = processCpuSeconds() - cpuStart;
            if (wall - lastReport >= 2.0 || frames == total) {
                lastReport = wall;
                std::printf("%6u %8.2f %8.2f %8.2f %8.2f %5.0f%%\n", frames, wall, video, wall - video, cpu,
                            wall > 0 ? 100 * cpu / wall : 0.0);
                std::fflush(stdout);
            }
            return frames < total;
        }, options);
    } catch (const std::exception& error) {
        std::printf("error: %s\n", error.what());
    }
    std::printf("size %ux%u, frames %u\n", width, height, frames);
    return frames == total ? 0 : 1;
}
