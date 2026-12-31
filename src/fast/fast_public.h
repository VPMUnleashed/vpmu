// license:BSD-3-Clause

// PinMAME FAST subsystem - what the driver (src/wpc/fast.c) calls. C linkage, so the C driver and the C++
// subsystem meet here and nowhere else.
//
// The subsystem holds the game's FAST board (fast_board.h: a Neuron, its I/O loop and its expansion boards), a
// loopback link for each of the board's buses, and the game's process. A Godot game: its pack as its maker
// ships it, on the official Godot of the game's version, with our GDExtension (vpmu_fast_gd, beside this
// library) for the one class of their engine's own, SerialPort, whose ports are the links. The game draws its screens
// in one window, which the extension keeps out of sight and hands each picture of to this library
// (fast_frames.h); the driver's screens are rectangles of it. An MPF game: its machine folder as its maker ships
// it, on MPF and MPF-MC of the game's version, kept once beside VPMU (mpf\<version>\, a Python that holds them),
// started by our launcher (mpf\vpmu_mpf.py, beside this library), whose pySerial ports vpmu://<bus> are the links,
// and which keeps MPF-MC's window out of sight and hands its pictures to this library the same way. A program game: the maker's own Linux programs (Pinball
// Brothers' Predator), under VPMU's ELF host (elf_host.exe, beside this library), started by P-ROC's game starter
// (src/proc/proc_game.h); its two serial lines, /dev/ttyACM0 (NET) and /dev/ttyACM1 (EXP), are the links, its windows'
// frames and its sound come through the host. Godot games run on
// Windows and Linux, the others on Windows only for now.

#ifndef INC_FAST_PUBLIC
#define INC_FAST_PUBLIC

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*fast_log_fn)(const char *line);

typedef struct { int x, y, width, height; int mirrored; } fast_rect;   /* mirrored: drawn so by the game, shown the right way round */

#define FAST_MAX_SCREENS 4

typedef struct {
	const char *machine;   /* the game's boards: "labyrinth", "fathom", "dune", "winchester", "predator" (fast_board.h); one
	                          that speaks LISY: "t3m", "spacehunt" (lisy_board.h) */
	const char *pack;      /* a Godot game: what Godot opens as its main pack, the set's zip (which the ROM builder ends
	                          with a pack trailer, so the engine finds the game's pack inside it) or a .pck. An MPF game:
	                          the set's zip (its machine folder, stored), which it runs from as it is, or a machine folder
	                          of the user's own (config\config.yaml, its modes and media); nothing writes to either */
	const char *state;     /* the game's state folder (PinMAME's nvram\<set>): a Godot game's user:// below Godot\, an
	                          MPF game's data (audits, high scores) below vpmu\data\; our files below vpmu\ */
	const char *godot;     /* a Godot game: the version it was made with ("4.4.1"); its official engine is kept once
	                          beside VPMU, in godot\<version>\ (the release export template, else the editor) */
	const char *mpf;       /* an MPF game: the MPF version it runs on ("0.57.1"); a Python that holds that MPF and its
	                          MPF-MC is kept once beside VPMU, in mpf\<version>\python.exe. NULL for a Godot game */
	int width, height;     /* the game's window, as the game asks for it */
	int screens;           /* how many of screen[] PinMAME shows */
	fast_rect screen[FAST_MAX_SCREENS];   /* each a rectangle of the game's window */
	const char *start;     /* a program game: its programs as the cabinet starts them, " ; " between, each with its
	                          environment before it (VPMU_... words the host's own). NULL for the others */
	const char *windows;   /* its windows, "1920x1080": a screen each, in order */
	int bundle;            /* an MPF game: 1 when its maker ships its config as MPF's production bundles (mpf_config.bundle,
	                          mpf_mc_config.bundle), which MPF loads by -P; it then keeps its data below vpmu\zip\data\ */
	const char *set;       /* its set's folder on the ROM path, there or not (game/root/ in it is the machine's root); pack: its zip, or NULL */
	const char *first;     /* a Godot game: the settings it starts with before its first boot, so that a part of the machine VPMU
	                          has is on: "file=text", the file in the engine's app_userdata ("GDCraze/user_settings.cfg").
	                          Once the game has a folder there, its settings are the player's. NULL: none */
} fast_start_info;

void fast_pinmame_set_log(fast_log_fn log);
/* the board powered, the links open and the game started. 0 with the reason in error when not */
int fast_pinmame_start(const fast_start_info *info, char *error, int error_size);
/* the game stopped (its process is the job's: nothing of it outlives the machine), the links closed */
void fast_pinmame_stop(void);
/* 1 while the game's process runs; the reason it does not in reason */
int fast_pinmame_running(char *reason, int reason_size);
/* while a program game's zip is unpacked (its first run): how far, 0-100, and a line that says so; -1 otherwise */
int fast_pinmame_preparing(char *what, int what_size);
/* a program game's sound, frames of 44.1 kHz stereo, from PinMAME's sound thread; 0: none (left and right untouched) */
int fast_pinmame_sound(short *left, short *right, int frames);

/* the board's I/O, from the machine's thread: the game's bytes in, the board's out, time on */
void fast_pinmame_pump(double now_ms);
int fast_pinmame_switches(void);
int fast_pinmame_drivers(void);
/* a switch as the game sees it: active is a ball on it, a button in (the board keeps it so whatever its mode) */
void fast_pinmame_set_switch(int number, int active, double now_ms);
int fast_pinmame_driver_on(int number, double now_ms);   /* held, or a pulse not over, with the watchdog running */
unsigned fast_pinmame_driver_pulses(int number);          /* pulses since the last call */
int fast_pinmame_watchdog(double now_ms);                 /* 1 while the board drives (the game feeds its watchdog) */
/* the expansion boards (0: the Neuron's own), their LEDs (0xRRGGBB) and motors (servo positions 0-255, -1 for none yet) */
int fast_pinmame_exp_boards(void);
int fast_pinmame_exp_leds(int board);
unsigned fast_pinmame_led(int board, int index);
int fast_pinmame_exp_motors(int board);
int fast_pinmame_motor(int board, int index);
int fast_pinmame_motor_run(int board, int index, double now_ms);   /* a DC motor or shaker: 1 forward, -1 back, 0 still */
/* the switches the machine's own mechanisms close (Predator's figure, which has a controller of its own): the i-th's number,
   -1 past the last; and a switch as the game sees it. PinMAME shows them as the board has them */
int fast_pinmame_own_switch(int i);
int fast_pinmame_switch(int number);
/* the mech board's (Barrels of Fun's Dune and Winchester): its steppers, where each was last sent in the game's own units;
   its coils, magnets and flashers (kind 'C', 'M', 'F') by its own ids: on now, fired since the last call. None on a
   machine without one. Its switches have the game's numbers, as the I/O loop's (fast_pinmame_set_switch) */
int fast_pinmame_mech_steppers(void);
double fast_pinmame_mech_position(int stepper);
int fast_pinmame_mech_on(char kind, int id, double now_ms);
unsigned fast_pinmame_mech_fires(char kind, int id);
/* the legacy RGB port's LEDs (MPF's rgb: bus, an FP-EXP-0800), or a LISY board's, 0xRRGGBB; none on a machine without one */
int fast_pinmame_rgb_leds(void);
unsigned fast_pinmame_rgb_led(int index, double now_ms);
/* the segment displays (MPF's seg: bus, an FP-DSP-0007), in the board's order, and their digits as the game last
   wrote them: a character (' ' blank), its points and its colour. fast_pinmame_seg: 0 for no such digit */
typedef struct { char c; int dot, comma; unsigned colour; } fast_seg_digit;
int fast_pinmame_seg_displays(void);
int fast_pinmame_seg_digits(int display);
int fast_pinmame_seg(int display, int digit, fast_seg_digit *out);
/* a screen, from the machine's thread: its rectangle of the newest picture scaled into dst, width x height 32-bit
   pixels (0x00RRGGBB, PinMAME's 32-bit colour), rows dst_pitch pixels apart, top first. 1: a new picture is in dst;
   0: none new, dst untouched; -1: none yet, or one written over while read (dropped; dst may hold part) */
int fast_pinmame_screen(int screen, unsigned int *dst, int dst_pitch, int width, int height);
/* one line: the links, what went each way, the board's counts, the pictures */
void fast_pinmame_counters(char *buffer, int size);

#ifdef __cplusplus
}
#endif

#endif
