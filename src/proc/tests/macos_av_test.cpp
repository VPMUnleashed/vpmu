// license:BSD-3-Clause
// Synthetic renderer and PCM decoder test; no game files or audio device.
#include "../av/av_decode.h"
#include "../av/av_audio.h"
#include "../av/av_draw.h"
#include "../av/av_files.h"
#include "../av/av_scene.h"

#include <cstdint>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace vpmu_proc;

static void check(bool result, const std::string &message)
{
    if (!result) throw std::runtime_error(message);
}

static void test_assets(const std::string &path, bool zip)
{
    std::string error;
    av_files files;
    const bool opened = zip ? files.open_zip(path, "game/tank/assets/", error) : files.open_folder(path, error);
    check(opened, "open assets: " + error);
    av_scene scene(files, [](const std::string &message) { std::fprintf(stderr, "%s\n", message.c_str()); }, k_version_171);
    check(scene.load_root(error), "load ROOT: " + error);
    check(!scene.screens().empty() && scene.screens()[0].width == 8 && scene.screens()[0].height == 8, "synthetic screen dimensions");
    av_draw draw(scene, files, k_version_171);
    scene.on_show = [&](av_obj *object) { draw.shown(object); };
    scene.on_hide = [&](av_obj *object) { draw.hidden(object); };
    scene.tick();
    std::vector<uint32_t> pixels(64, 0x12345678);
    std::vector<av_out> screens {{ scene.screens()[0].root, pixels.data(), 8, 8, false }};
    draw.draw(screens);
    check(screens[0].fresh, "first frame");
    check((pixels[0] & 0xffffff) == 0xff0000, "red rectangle");
    check((pixels[4] & 0xffffff) == 0x00ff00, "green synthetic PNG");
    check((pixels[63] & 0xffffff) == 0, "black background");
    scene.handle(json::parse(R"({"setAttribute":{"id":"tile","fillColor":[0,0,255]}})"));
    scene.tick();
    draw.draw(screens);
    check(screens[0].fresh, "updated frame");
    check((pixels[0] & 0xffffff) == 0x0000ff, "rectangle changed to blue");
    check((pixels[4] & 0xffffff) == 0x00ff00, "PNG survives scene update");

    const av_blob wav = files.get("sounds/synthetic.wav");
    check(bool(wav), "synthetic WAV found");
    unsigned long long frames = 0;
    av_decoder *decoder = av_decoder_open(wav.data, wav.size, "wav", 44100, &frames);
    check(decoder != nullptr, "open WAV decoder");
    std::vector<short> samples(32, 0);
    const unsigned long long n = av_decoder_read(decoder, samples.data(), 16);
    av_decoder_close(decoder);
    check(n == 16 && frames == 16, "WAV frame count");
    for (size_t i = 0; i < 16; ++i)
        check(samples[i * 2] == 10000 && samples[i * 2 + 1] == -10000, "stereo PCM samples");

    av_audio audio(files, scene, [](const std::string &message) { std::fprintf(stderr, "%s\n", message.c_str()); }, "", true);
    audio.command("beep", json::parse(R"({"play":true})"));
    int16_t left[16] = {}, right[16] = {};
    bool mixed = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < deadline) {
        audio.update();
        if (audio.mix(left, right, 16)) { mixed = true; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    check(mixed && left[0] > 0 && right[0] < 0, "synthetic stereo mixer output");
    std::printf("synthetic %s: frames, PNG, scene update, WAV and stereo mix passed\n", zip ? "ZIP" : "folder");
}

int main(int argc, char **argv)
{
    try {
        check(argc == 3, "usage: macos_av_test <assets-directory> <assets-zip>");
        test_assets(argv[1], false);
        test_assets(argv[2], true);
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
