// license:BSD-3-Clause

// Linux: where a game on Godot (Barrels of Fun's, Looney Tunes) or on Unity (Spooky's, and Alice Cooper's display) draws,
// for those that start one (fast_linux.cpp, spooky_pinmame.cpp, ../proc/proc_game.cpp).
//
//   none     no window at all: the shim gives the engine an X11 display of its own and the GPU (host/godot_screen.c).
//            The game is given no socket of the user's X server or Wayland compositor, and needs neither
//   window   a window on the user's desktop, over X11, parked out of sight (host/spooky_host_linux.c)
//
// VPMU_GODOT_SCREEN=none or =window says which. Without it: none, and once more in the window when that comes to nothing (no
// graphics card for it, a driver that draws on the CPU: the game ends before its first picture) and there is an X11
// display. A driver on the CPU draws without a window too, slowly, where the window is not to be had or not wanted.
// The library's log says which it is, and why. SPOOKY_HOST_WINDOW=show (the window kept in sight) is the window too.
#pragma once
#ifdef __linux__

#include "spooky_sandbox.h"

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace godot_screen {

constexpr char k_bwrap[] = "bubblewrap did not start the game: ";

// the official engine of the version, kept once beside VPMU: its release export template, else its editor (which runs a
// game's pack the same). "": error says why
inline std::string engine(const std::string &lib, const std::string &version, std::string &error)
{
	const std::string beside = "godot/" + version + "/";
	std::string there;
	for (const std::string &name : { std::string("linux_release.x86_64"), "Godot_v" + version + "-stable_linux.x86_64" }) {
		const std::string file = lib + "/" + beside + name;
		struct stat st;
		if (stat(file.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
		if (access(file.c_str(), X_OK) == 0) return file;
		if (there.empty()) there = beside + name;
	}
	error = there.empty() ? "Godot " + version + " is not beside VPMU (" + beside + "): in the VPMU app, Games, its Install puts it there"
		: "Godot " + version + " is there but may not be run: make " + there + " executable (chmod +x)";
	return std::string();
}

// whether DISPLAY names an X11 display that answers; why: what is wrong with it
inline bool x11_answers(std::string &why)
{
	const char *display = getenv("DISPLAY");
	if (!display || !*display) { why = "DISPLAY is not set"; return false; }
	const std::string name = display;
	const size_t colon = name.rfind(':');
	if (colon == std::string::npos) { why = "DISPLAY is \"" + name + "\", which names no X11 display"; return false; }
	// one over the network (ssh's localhost:10.0) is left to Xlib
	if (colon != 0 && name.compare(0, colon, "unix") != 0) return true;
	const std::string path = "/tmp/.X11-unix/X" + name.substr(colon + 1, name.find('.', colon) - colon - 1);
	// as Xlib does: first the socket that has only a name (Linux's own kind), then the file. A server that may not write in
	// that folder (WSL's is read-only) has only the first
	for (const size_t file : { size_t(0), size_t(1) }) {
		sockaddr_un at {};
		at.sun_family = AF_UNIX;
		if (path.size() + 2 > sizeof at.sun_path) break;
		memcpy(at.sun_path + 1 - file, path.c_str(), path.size() + 1);
		const int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		const bool ok = s >= 0 && connect(s, reinterpret_cast<sockaddr *>(&at), socklen_t(offsetof(sockaddr_un, sun_path) + 1 + path.size())) == 0;
		if (s >= 0) close(s);
		if (ok) return true;
	}
	why = "the X11 display " + name + " does not answer";
	return false;
}

struct choice {
	bool window = false;
	bool again = false;   // without a window, and with one when that comes to nothing
	std::string why;      // for the log
};

// false: the window is wanted and there is no display for it (error)
inline bool choose(choice &c, std::string &error)
{
	const char *asked = getenv("VPMU_GODOT_SCREEN"), *show = getenv("SPOOKY_HOST_WINDOW");
	const std::string how = asked ? asked : "";
	std::string no_x11;
	c = choice();
	if (how == "none") c.why = "VPMU_GODOT_SCREEN=none";
	else if (how == "window" || (show && strcmp(show, "show") == 0)) {
		c.window = true;
		c.why = how == "window" ? "VPMU_GODOT_SCREEN=window" : "SPOOKY_HOST_WINDOW=show";
		if (!x11_answers(no_x11)) {
			error = "the game's window needs X11 (XWayland on a Wayland desktop): " + no_x11 + " (" + c.why + ")";
			return false;
		}
	} else {
		c.again = x11_answers(no_x11);
		c.why = c.again ? "the default" : "the default; no window to fall back on: " + no_x11;
	}
	if (!how.empty() && how != "none" && how != "window") c.why += " (VPMU_GODOT_SCREEN is \"" + how + "\": it takes none or window)";
	return true;
}

// what the shim is told (width, height: the game's own size), and the sockets its sandbox leaves out
inline void apply(const choice &c, int width, int height, std::vector<std::pair<std::string, std::string>> &for_engine,
	spooky_sandbox::paths &box)
{
	const std::string size = std::to_string(width) + "x" + std::to_string(height);
	if (c.window) {
		for_engine.push_back({ "SPOOKY_HOST_PARK", "1" });
		for_engine.push_back({ "SPOOKY_HOST_SIZE", size });
	} else {
		for_engine.push_back({ "SPOOKY_HOST_SCREEN", size });
		if (!c.again) for_engine.push_back({ "SPOOKY_HOST_SCREEN_CPU", "1" });
	}
	box.x11 = c.window;
	box.wayland = false;   // Godot would go to it when X11 fails, with a window that cannot be parked
}

// the engine's own arguments. A window out of sight gets about one frame a second from vsync, and without a window there
// is none, so the engine keeps the time itself, at the cabinet's 60 frames a second
inline std::vector<std::string> arguments(int width, int height)
{
	return { "--display-driver", "x11", "--disable-vsync", "--max-fps", "60", "--resolution", std::to_string(width) + "x" + std::to_string(height) };
}

// the engine's environment: without a window it is not told of the user's displays (the network is shared, and an X server
// listens there too)
inline void hide_displays(const choice &c, std::vector<std::pair<std::string, std::string>> &set)
{
	if (!c.window) set.push_back({ "DISPLAY", std::string() });
	set.push_back({ "WAYLAND_DISPLAY", std::string() });
}

// all that for a game on Unity, in its environment. The shim takes its pictures at the buffer swap, and parks its window with
// that. Its window code is SDL's: X11, whatever SDL_VIDEODRIVER says for VPX, as a window on Wayland could be neither left
// out nor parked
inline void apply_unity(const choice &c, int width, int height, std::vector<std::pair<std::string, std::string>> &set,
	spooky_sandbox::paths &box)
{
	if (!c.window) apply(c, width, height, set, box);
	box.x11 = c.window;
	box.wayland = false;
	hide_displays(c, set);
	set.push_back({ "SDL_VIDEODRIVER", "x11" });
}

// a game that ended before its first picture: whether to start it once more, in the window. Not after an end without an
// error, nor when bubblewrap did not start it. c is the window's then
inline bool in_window_now(choice &c, bool error_end, const std::string &reason)
{
	if (!c.again || !error_end || reason.rfind(k_bwrap, 0) == 0) return false;
	c = choice();
	c.window = true;
	c.why = "without one: " + reason;
	return true;
}

// a game that ended with an error: why, by a line of bubblewrap's or the shim's in its output; "" when there is none
inline std::string why_ended(const std::string &output)
{
	std::ifstream in(output);
	std::string line;
	for (int i = 0; i < 400 && std::getline(in, line); i++) {
		if (line.rfind("bwrap: ", 0) == 0) return k_bwrap + line.substr(7, 80);
		if (line.rfind("vpmu: ", 0) == 0) return line.substr(6, 120);
	}
	return std::string();
}

} // namespace godot_screen

#endif
