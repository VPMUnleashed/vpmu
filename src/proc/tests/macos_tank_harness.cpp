// license:BSD-3-Clause
// Explicit local-only diagnostic, using isolated paths supplied by the caller.
#include "../proc_board.h"
#include "../proc_game.h"
#include "../proc_link.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

using namespace vpmu_proc;
int main(int argc, char **argv)
{
    if (argc != 5) {
        std::fprintf(stderr, "usage: proc_tank_macos_harness <new-set-folder> <rom-zip> <isolated-state> <seconds>\n");
        return 2;
    }
    const int seconds = std::atoi(argv[4]);
    if (seconds < 1 || seconds > 600) return 2;
    vpmu_proc::link board_link;
    std::string error;
    if (!board_link.open(error)) { std::fprintf(stderr, "board: %s\n", error.c_str()); return 1; }
    board simulated_board;
    game machine([](const std::string &line) { std::fprintf(stderr, "game: %s\n", line.c_str()); });
    game_setup setup;
    setup.set = argv[1];
    setup.zip = argv[2];
    setup.state = argv[3];
    setup.start = "USING_AVCONTROLLER=1 VPMU_PROC_IMPORT=. procgame.game.skeletongame:run_proc_game:tank.tank_main.TankGame:0.002";
    setup.code = "tank";
    setup.python = "3.14";
    setup.display_port = 16726;
    setup.display_version = "1.7.1";
    setup.width = 1920;
    setup.height = 1080;
    setup.folders = "local_config";
    setup.config = "local_config/config.yaml=;use_desktop=false;default_modes.dmd=false;default_modes.osc_input=false;default_modes.service_mode=false";
    setup.link = board_link.address();
    if (!machine.start(setup, error)) { std::fprintf(stderr, "start: %s\n", error.c_str()); return 1; }
    const auto start = std::chrono::steady_clock::now();
    std::vector<uint32_t> frame(320 * 180);
    unsigned frames = 0, nonblack = 0, audio = 0;
    double connected_at = -1;
    bool live = true;
    int last_percent = -1;
    while (std::chrono::steady_clock::now() - start < std::chrono::seconds(seconds)) {
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        machine.pump();
        const int percent = machine.preparing();
        if (percent >= 0 && percent / 10 != last_percent) {
            last_percent = percent / 10;
            std::fprintf(stderr, "unpacking: %d%%\n", percent);
        }
        if (!machine.running(error)) { std::fprintf(stderr, "game ended: %s\n", error.c_str()); live = false; break; }
        std::vector<uint8_t> in, out;
        std::vector<std::string> notes;
        bool fresh = false;
        board_link.take(in, fresh, notes);
        if (fresh) simulated_board.restart_link();
        if (!in.empty()) simulated_board.receive(in.data(), in.size(), ms, out);
        else simulated_board.tick(ms);
        if (!out.empty()) board_link.send(out);
        if (machine.frame(frame.data(), 320, 320, 180) == 1) {
            ++frames;
            for (const uint32_t pixel : frame) if (pixel & 0x00ffffff) { ++nonblack; break; }
        }
        int16_t left[256], right[256];
        if (machine.sound(left, right, 256)) ++audio;
        const auto current = board_link.get_stats();
        if (connected_at < 0 && current.connects && current.bytes_in) connected_at = ms;
        if (connected_at >= 0 && ms - connected_at >= 5000 && nonblack) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const auto stats = board_link.get_stats();
    std::printf("result: host_alive=%d board_connections=%llu board_bytes_in=%llu frames=%u nonblack=%u audio_blocks=%u\n",
        live, static_cast<unsigned long long>(stats.connects), static_cast<unsigned long long>(stats.bytes_in), frames, nonblack, audio);
    machine.stop();
    board_link.close();
    return live && stats.connects && stats.bytes_in && nonblack ? 0 : 1;
}
