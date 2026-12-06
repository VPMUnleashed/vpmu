// spike2_lptest's window (--window; vpmu_view is lptest built with it on): the game's displays drawn
// live in a window of their own, its sound through the speakers, and keys that close the cabinet's
// switches, as VPX's keys do on a table. Windows only (GDI and waveOut: nothing to ship beside it).
#pragma once

#include "../libpinmame/libpinmame.h"

#include <string>

namespace lpview {

// A title's cabinet switches, by the numbers its VPX script uses (spike2.vbs's spike2Cabinet for
// Stern SPIKE 2; wpc.vbs's for the Williams-numbered remakes; cgc.vbs's for Pulp Fiction), 0 where
// the title has none. Coins 2-4 follow coin 1; Plus, Minus and Back follow Select, `service_step`
// apart (Stern counts up from Select, Williams down from Enter). ul/ur: an upper flipper, or the
// button's second switch. `extra`: lptest options the title's table always gives its machine
// (switches closed at rest, motors), applied before the command line's own.
struct cabinet {
	int coin = 0, start = 0, launch = 0, tilt = 0, slam = 0, door = 0;
	int ll = 0, lr = 0, ul = 0, ur = 0;
	int service = 0, service_step = 1;
	const char *extra = "";
	bool known = false;
};
cabinet cabinet_for(const std::string &set);

struct options {
	std::string set;
	cabinet cab;
	int (*get_switch)(int) = nullptr;
	void (*set_switch)(int, int) = nullptr;
	bool sound = true;
	bool background = false; // open without taking the keyboard (--background: a test beside other work)
	int pulse_ms = 200; // a switch pressed by number is closed this long
};

// The window, on a thread of its own (it pumps its own messages); false if it could not be made
bool open(const options &o);
// From the library's callbacks (the emulation's thread): copy and hand on, never wait on the window
void display_updated(int index, const void *data, const PinmameDisplayLayout *l);
void audio_available(int channels, int rate);
void audio_updated(const float *samples, int frames);
// Esc, Q, the window's close box or Ctrl+C: the caller stops the machine (NVRAM saved), then close()s
bool closing();
void request_close();
void close();

} // namespace lpview
