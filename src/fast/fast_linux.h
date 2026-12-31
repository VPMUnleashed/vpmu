// license:BSD-3-Clause
//
// VPMU's FAST subsystem on Linux: the process of a game made with Godot (fast_pinmame.cpp has the board, its links and
// the pictures, and starts the game on Windows).
//
// The official engine of the game's version, kept once beside VPMU (godot/<version>/), opens the set as its main pack,
// inside bubblewrap (../spooky/spooky_sandbox.h): of the user's files it sees the set and VPMU's folder, both read-only,
// and the state folder. It starts under the library Spooky's players run under (libspooky_host.so), which gives it a
// screen without a window (or keeps its window out of sight: ../spooky/godot_screen_mode.h), starts none of the programs
// the game asks for and ends the game when VPMU goes away; our extension (vpmu_fast_gd.so) gives it the board's ports
// and puts its pictures in the frame block, as on Windows.
#pragma once
#ifdef __linux__

#include "../spooky/godot_screen_mode.h"

#include <sys/types.h>

#include <mutex>
#include <string>
#include <vector>

namespace fast_linux {

struct setup {
	std::string pack, state;            // the set; the folder for what the game writes
	std::string version;                // Godot's
	std::string first;                  // the settings it starts with before its first boot (fast_public.h)
	int width = 0, height = 0;          // its picture
	std::string links, token, frames;   // what the extension is told: the board's links, their token, the frame block
};

class game {
public:
	using log_fn = void (*)(const char *fmt, ...);
	explicit game(log_fn log) : m_log(log) {}
	bool start(const setup &s, std::string &error);
	bool start_in_window(std::string &reason);   // ended before its first picture: once more, in a window; false: no (reason)
	void stop();                       // asked to end, and ended after three seconds (a library that goes without: the lifeline)
	bool alive(std::string &reason);   // false: why not
	bool pause(bool on);               // every process of it stops where it is, or goes on; false: there is none
	static bool is_file(const std::string &path);

private:
	bool start(std::string &error);    // m_setup, as m_screen says
	bool launch(const std::string &program, const std::vector<std::string> &args, size_t engine_at, const std::vector<std::string> &env,
		const std::string &folder, const std::string &output, int lifeline, std::string &error);
	bool ended();                      // reaped, if it has just ended

	log_fn m_log;
	setup m_setup;
	godot_screen::choice m_screen;     // where the game draws
	std::mutex m_mu;                   // m_pid, m_ended and m_status: the links' thread pauses the game
	pid_t m_pid = 0;                   // the one started, and its process group's
	bool m_ended = false;
	int m_status = 0;
	int m_lifeline = -1;               // our end of a pipe whose other end the game holds
	std::string m_output;              // the file of what it says, bubblewrap's own errors first
};

} // namespace fast_linux

#endif
