// license:BSD-3-Clause

// A game on Godot or Unity with no window system: part of libspooky_host.so (godot_screen.c says how)
#pragma once

// SPOOKY_HOST_SCREEN ("3286x768"): on, a screen that big. 0: not asked for, or not a size
int godot_screen_init(const char *size, void (*log)(const char *fmt, ...));
// the program's dlsym(name): the stand-in for that function, or NULL when the real one is to be used (real: what the
// system has for it, NULL when nothing)
void *godot_screen_fn(const char *name, void *real);
