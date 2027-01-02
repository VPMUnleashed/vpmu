// license:BSD-3-Clause
// Diagnostic only: compare the first synthetic audio and video outputs at av_display.
#include "../av/av_display.h"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

using namespace vpmu_proc;
using clock_type = std::chrono::steady_clock;

static void check(bool result, const std::string &message)
{
    if (!result) throw std::runtime_error(message);
}

static void measure(const std::string &assets, int trial)
{
    std::mutex mutex;
    std::condition_variable changed;
    bool ready = false, armed = false, video_seen = false;
    clock_type::time_point video_at;
    av_display display([](const std::string &) {});
    display.maker_version("1.7.1");
    std::string error;
    check(display.start("", "", assets, "", [](const std::string &) { return true; },
        [&](int screen, const uint32_t *pixels, int width, int height) {
            if (screen != 0 || width != 1920 || height != 1080) return;
            const uint32_t p = pixels[size_t(height / 2) * size_t(width) + size_t(width / 2)];
            const unsigned red = (p >> 16) & 255, blue = p & 255;
            std::lock_guard<std::mutex> lock(mutex);
            if (!armed && blue > 200 && red < 40) ready = true;
            if (armed && red > 200 && blue < 40 && !video_seen) {
                video_at = clock_type::now();
                video_seen = true;
            }
            changed.notify_all();
        }, error), "display start: " + error);
    {
        std::unique_lock<std::mutex> lock(mutex);
        check(changed.wait_for(lock, std::chrono::seconds(10), [&] { return ready; }), "initial frame timed out");
        armed = true;
    }
    const auto start = clock_type::now();
    // The video's enableSync in the fixture starts its matching sound, as the game's scenes do.
    display.message(R"({"setAttribute":{"id":"video","enabled":true}})");
    bool heard = false;
    clock_type::time_point audio_at, first_video;
    const auto deadline = start + std::chrono::seconds(10);
    auto next = start;
    while (clock_type::now() < deadline) {
        int16_t left[441] = {}, right[441] = {};
        if (!heard && display.sound(left, right, 441)) {
            for (int i = 0; i < 441; ++i) {
                if (left[i] > 100 || left[i] < -100 || right[i] > 100 || right[i] < -100) {
                    audio_at = clock_type::now();
                    heard = true;
                    break;
                }
            }
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (heard && video_seen) { first_video = video_at; break; }
        }
        next += std::chrono::milliseconds(10);
        std::this_thread::sleep_until(next);
    }
    display.stop();
    check(heard && first_video != clock_type::time_point(), "audio or video did not start");
    const double a = std::chrono::duration<double, std::milli>(audio_at - start).count();
    const double v = std::chrono::duration<double, std::milli>(first_video - start).count();
    std::printf("run %d: audio %.1f ms, video %.1f ms, video minus audio %+.1f ms\n", trial, a, v, v - a);
}

int main(int argc, char **argv)
{
    try {
        check(argc == 2, "usage: macos_sync_probe <synthetic-assets>");
        for (int i = 1; i <= 5; ++i) measure(argv[1], i);
        std::puts("diagnostic only: excludes VPX rendering and physical audio/display latency");
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
