// license:BSD-3-Clause

// VPMU's P-ROC subsystem - the game's processes: its display and the game (see proc_public.h for the set).
//
// A P-ROC game is a program on the cabinet's PC: for Alice Cooper's Nightmare Castle, Python 2.7 running the
// maker's procgame code, and a Unity program for the LCD that the game sends its pictures' commands to over
// 127.0.0.1 (it must already listen when the game gets there). The library starts both as its children, that
// end with it (Windows: one job; Linux: one process group, ended by the display's host when the library's
// lifeline closes): the display under VPMU's Unity host (spooky_host, beside the library, which takes its frames
// for PinMAME's screen: spooky_frames.h), then, once the display listens on its port, the game under VPMU's
// Python host (proc_host.py, beside the library), with the board's link in VPMU_PROC_LINK. On Windows the
// display is Unity's Windows player and Python the set's player/windows/python; on Linux the update's own Linux
// player and the set's player/linux/python, both inside bubblewrap (spooky_sandbox.h). A game with no
// Unity display: its own windows' frames taken by the host (game_setup::screens), or VPMU's stand-in for its display
// program (Hot Wheels); on Linux the game's host then watches the lifeline itself. A game that is a Linux program of
// its own (Pinball Brothers' Alien) runs under VPMU's ELF host on Windows, and natively on Linux, inside bubblewrap
// under libspooky_host.so and libproc_native.so (proc_game.cpp's start_program). Not on a Mac yet.
//
// When the machine stops running (PinMAME paused) both are suspended (Linux: stopped, SIGSTOP), and the next
// pump resumes them, as Spooky's game is.

#ifndef INC_PROC_GAME
#define INC_PROC_GAME

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace vpmu_proc {

struct game_setup {
	std::string set;        // the set's folder
	std::string zip;        // <set>.zip, unpacked once into that folder (spooky_unpack.h); empty for none
	std::string state;      // what the game writes (the cabinet's /game, but code/): empty for the set's game\ folder
	std::string start;      // module:function:argument in the code folder
	std::string display;    // the Unity display's folder below the code folder; empty for none
	int display_port = 0;   // where the game reaches the display: the game starts once the display listens there
	int width = 0, height = 0;
	std::string folders;    // the cabinet's folders below /game the game writes in, space-separated: made when missing
	std::string code = "code";   // the cabinet's folder below /game the game is in (game/<code> in the set)
	std::string screens;    // the game's own windows, "1366x768 640x480": the host takes their frames (VPMU_PROC_FRAMES)
	std::string config;     // the cabinet's settings file the host makes at the first boot (VPMU_PROC_CONFIG)
	std::string unity;      // the display's Unity version: with it the display runs from the set's zip, too
	std::string link;       // the board's link address (VPMU_PROC_LINK)
	bool sound = false;     // a Linux program's /dev/dsp into PinMAME's sound (game::sound; VPMU_PROC_SOUND,
	                        // proc_sound_ring.h), not this computer's sound out: its machine must read game::sound
	bool respawn = false;   // a Linux program that ends starts again a second later, as its cabinet's init has it
	                        // (Pinball Brothers' S02pinprog and S11vidprog: while true; do ./pinprog; sleep 1; done).
	                        // The game ends itself so (leaving its service menu): it is not the end
	std::string python;     // the game's Python beside the library: "3.14" (python3.14\python.exe); empty: 2.7 (python\python.exe)
	std::string display_version;   // the maker's display program the game is made for, as VPMU's display draws: "1.7.1"; empty: 1.1.3
	std::string display_program;   // Windows: that program in the set ("/apiav"), run in place of VPMU's display; empty: VPMU's
};

// Windows: the game's programs run apart from this computer's files and network (vpmu_common/vpmu_container.h). Before the
// board's link is made; the line for the log. Nothing on other systems (empty), where the sandbox is made with each program
std::string enter_container(const game_setup &setup);
// the container's end, after the link's. True when there was one
bool leave_container();

class game {
public:
	using log_fn = std::function<void(const std::string &line)>;
	explicit game(log_fn log);
	~game();
	game(const game &) = delete;
	game &operator=(const game &) = delete;

	// the display started (and the game, when there is no display to wait for). false with the reason
	bool start(const game_setup &setup, std::string &error);
	// from the machine's thread, as it runs: starts the game once its display listens; resumes a pause
	void pump();
	void stop();
	// true while it runs or is starting; the reason when not
	bool running(std::string &reason) const;
	// the display's newest frame scaled into dst (spooky_frames.h's read_newest): 1 new, 0 none new, -1 none.
	// screen: which of the game's own windows (game_setup::screens), 0 the first
	int frame(uint32_t *dst, int dst_pitch, int width, int height, int screen = 0);
	// the game's sound when VPMU plays it (Hot Wheels' display program's, or a Linux program's with
	// game_setup::sound), from PinMAME's sound thread: frames frames of 44.1 kHz stereo; false when none plays
	// (left and right untouched)
	bool sound(int16_t *left, int16_t *right, int frames);
	// a line: what runs, frames written and shown, pauses
	std::string describe() const;
	// while the set's zip is unpacked: how far (0-100); -1 otherwise
	int preparing() const;

private:
	bool start_processes(std::string &error);
	struct impl;
	std::unique_ptr<impl> m;
};

} // namespace vpmu_proc

#endif
