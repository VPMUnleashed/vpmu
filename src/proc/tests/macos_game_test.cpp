// license:BSD-3-Clause
// End-to-end synthetic game::start test, never linked into the VPMU library.
#include "../proc_game.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace vpmu_proc;
static void check(bool result, const std::string &message)
{
    if (!result) throw std::runtime_error(message);
}
static int heartbeat(const std::string &path)
{
    int value = -1;
    std::ifstream(path) >> value;
    return value;
}

static int run(int argc, char **argv)
{
    check(argc == 7, "usage: macos_game_test <root> <board-link> <profile> <python> <host> <module-dir>");
    const std::string root = argv[1], state = root + "/state";
    check(setenv("VPMU_SYNTH_TEST_PROFILE", argv[3], 1) == 0 && setenv("VPMU_SYNTH_TEST_PYTHON", argv[4], 1) == 0
        && setenv("VPMU_SYNTH_TEST_HOST", argv[5], 1) == 0 && setenv("VPMU_SYNTH_TEST_MODULE", argv[6], 1) == 0,
        "set test-only paths");
    game_setup setup;
    setup.set = root + "/set";
    setup.state = state;
    setup.code = "code";
    setup.start = "synthetic_game:run";
    setup.link = argv[2];
    setup.display_port = 1;
    setup.width = setup.height = 16;
    game machine([](const std::string &line) { std::fprintf(stderr, "%s\n", line.c_str()); });
    std::string error;
    game_setup invalid = setup;
    invalid.start = "not_a_synthetic_fixture:run";
    check(!machine.start(invalid, error), "non-fixture start must be rejected");
    invalid = setup;
    invalid.set = root + "/missing-set";
    check(!machine.start(invalid, error) && !error.empty(), "missing asset folder must fail cleanly");
    check(machine.start(setup, error), "start synthetic game: " + error);

    std::vector<uint32_t> pixels(256);
    int16_t left[16] = {}, right[16] = {};
    bool saw_frame = false, saw_sound = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (std::chrono::steady_clock::now() < deadline) {
        machine.pump();
        check(machine.running(error), "synthetic game ended: " + error);
        if (machine.frame(pixels.data(), 16, 16, 16) == 1) {
            const uint32_t clear = pixels[8 * 16 + 1], half = pixels[8 * 16 + 7], solid = pixels[8 * 16 + 14];
            const unsigned hr = (half >> 16) & 255, hg = (half >> 8) & 255;
            saw_frame |= ((clear >> 8) & 255) > 200 && ((clear >> 16) & 255) < 30
                && ((solid >> 16) & 255) > 200 && hr > 80 && hr < 160 && hg > 80 && hg < 160;
        }
        if (!saw_sound && machine.sound(left, right, 16)) saw_sound = left[0] > 0 && right[0] < 0;
        if (saw_frame && saw_sound && heartbeat(state + "/heartbeat") >= 2) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    check(saw_frame && saw_sound && heartbeat(state + "/heartbeat") >= 2, "board, alpha frame, audio and heartbeat");
    machine.pump();
    std::this_thread::sleep_for(std::chrono::milliseconds(650));
    const int paused = heartbeat(state + "/heartbeat");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    check(paused >= 0 && heartbeat(state + "/heartbeat") == paused, "heartbeat stops when pumping pauses");
    bool resumed = false;
    const auto resume_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (std::chrono::steady_clock::now() < resume_deadline) {
        machine.pump();
        check(machine.running(error), "synthetic game did not resume: " + error);
        if (heartbeat(state + "/heartbeat") > paused) { resumed = true; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    check(resumed, "heartbeat resumes with pumping");
    machine.stop();
    check(!machine.running(error), "synthetic game stopped");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const int after_stop = heartbeat(state + "/heartbeat");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    check(after_stop >= 0 && heartbeat(state + "/heartbeat") == after_stop, "synthetic heartbeat remains stopped");
    std::puts("synthetic game::start: P-ROC, display, VP9 alpha, sound, pause, resume and stop passed");
    return 0;
}

int main(int argc, char **argv)
{
    try { return run(argc, argv); }
    catch (const std::exception &error) { std::fprintf(stderr, "FAIL: %s\n", error.what()); return 1; }
}
