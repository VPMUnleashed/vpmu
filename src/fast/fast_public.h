// license:BSD-3-Clause

// PinMAME FAST subsystem - what the driver (src/wpc/fast.c) calls. C linkage, so the C driver and the C++
// subsystem meet here and nowhere else.
//
// The subsystem holds the game's FAST board (fast_board.h: a Neuron, its I/O loop and its expansion boards), a
// loopback link for each of the board's two buses, and the game's process: the game's Godot pack as its maker
// ships it, on the official Godot of the game's version, with our GDExtension (vpmu_fast_gd.dll, beside this
// library) for the one class of their engine's own, SerialPort, whose ports are the links. The game draws its screens
// in one window, which the extension keeps out of sight and hands each picture of to this library
// (fast_frames.h); the driver's screens are rectangles of it. Windows only for now.

#ifndef INC_FAST_PUBLIC
#define INC_FAST_PUBLIC

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*fast_log_fn)(const char *line);

typedef struct { int x, y, width, height; } fast_rect;

#define FAST_MAX_SCREENS 4

typedef struct {
	const char *machine;   /* the game's boards: "labyrinth" (fast_board.h) */
	const char *pack;      /* what Godot opens as its main pack: the set's zip (which the ROM builder ends with a pack
	                          trailer, so the engine finds the game's pack inside it) or a .pck */
	const char *state;     /* the game's state folder (PinMAME's nvram\<set>): its user:// below Godot\, our files below vpmu\ */
	const char *godot;     /* the Godot version the game was made with ("4.4.1"): its official engine is kept once beside
	                          VPMU, in godot\<version>\ (the release export template, else the editor) */
	int width, height;     /* the game's window, as the game asks for it */
	int screens;           /* how many of screen[] PinMAME shows */
	fast_rect screen[FAST_MAX_SCREENS];   /* each a rectangle of the game's window */
} fast_start_info;

void fast_pinmame_set_log(fast_log_fn log);
/* the board powered, the links open and the game started. 0 with the reason in error when not */
int fast_pinmame_start(const fast_start_info *info, char *error, int error_size);
/* the game stopped (its process is the job's: nothing of it outlives the machine), the links closed */
void fast_pinmame_stop(void);
/* 1 while the game's process runs; the reason it does not in reason */
int fast_pinmame_running(char *reason, int reason_size);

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
