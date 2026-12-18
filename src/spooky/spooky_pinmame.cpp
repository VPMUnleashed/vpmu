// license:BSD-3-Clause

// The C contract with the PinMAME driver: see spooky_public.h

#include "spooky_public.h"
#include "spooky_machine.h"

#include <chrono>
#include <cstdio>
#include <memory>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace {

void (*g_log)(const char *line);
std::unique_ptr<spooky_machine> g_machine;
std::vector<uint8_t> g_pixels;
int g_width, g_height;

uint64_t now_ms() // the game runs in real time, whatever the emulation's speed
{
	return 1000 + uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

fs::path beside_library() // vpmu_unity.exe ships beside the library
{
#ifdef _WIN32
	HMODULE self = nullptr;
	wchar_t name[MAX_PATH * 4];
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&beside_library), &self);
	if (GetModuleFileNameW(self, name, DWORD(sizeof(name) / sizeof(name[0])))) return fs::path(name).parent_path();
#endif
	return {};
}

void say(char *to, unsigned size, const std::string &text) { if (to && size) std::snprintf(to, size, "%s", text.c_str()); }

} // namespace

void spooky_pinmame_set_log(void (*log)(const char *line)) { g_log = log; }

int spooky_pinmame_start(const char *set, const char *game, char *error, unsigned error_size)
{
	spooky_pinmame_stop();
	std::string why;
	try {
		g_machine = std::make_unique<spooky_machine>([](const std::string &s) { if (g_log) g_log(s.c_str()); });
		spooky_machine::setup s;
		std::error_code ec;
		s.player = beside_library() / "vpmu_unity.exe";
		s.uptest = fs::absolute(fs::path(set) / "uptest", ec);
		s.assets = fs::absolute(fs::path(set) / "assets", ec);
		s.game = fs::absolute(fs::path(game), ec);
		if (g_machine->start(s, why)) return 1;
	} catch (const std::exception &e) {
		why = e.what();
	}
	g_machine.reset();
	say(error, error_size, why);
	return 0;
}

void spooky_pinmame_stop(void) { g_machine.reset(); g_pixels.clear(); }
void spooky_pinmame_run(void) { if (g_machine) g_machine->poll(now_ms()); }

int spooky_pinmame_running(char *reason, unsigned size)
{
	std::string why;
	if (g_machine && g_machine->running(why)) return 1;
	say(reason, size, why);
	return 0;
}

void spooky_pinmame_set_switch(int n, int on) { if (g_machine) g_machine->board().set_switch(n, on != 0, now_ms()); }
int spooky_pinmame_coil(int n) { return g_machine && g_machine->board().coil_on(n, now_ms()); }
unsigned spooky_pinmame_led(int n) { return g_machine ? g_machine->board().led(n, now_ms()) : 0; }
int spooky_pinmame_servo(int n) { return g_machine ? g_machine->board().servo(n) : -1; }
int spooky_pinmame_stepper(void) { return g_machine ? int(g_machine->board().stepper_position()) : 0; }
int spooky_pinmame_button_lamps(void) { return g_machine ? (g_machine->board().start_lamp() ? 1 : 0) | (g_machine->board().launch_lamp() ? 2 : 0) : 0; }

unsigned spooky_pinmame_picture(unsigned have, const unsigned char **pixels, int *width, int *height)
{
	if (!g_machine) return 0;
	const unsigned n = g_machine->picture(have, g_pixels, g_width, g_height);
	*pixels = g_pixels.empty() ? nullptr : g_pixels.data();
	*width = g_width;
	*height = g_height;
	return n;
}

unsigned spooky_pinmame_sound(short *stereo, unsigned frames) { return g_machine ? g_machine->sound(stereo, frames) : 0; }
