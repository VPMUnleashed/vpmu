// license:BSD-3-Clause

// VPMU's Pinball Brothers subsystem - what a machine driver calls (src/wpc/pb.c). C linkage, so the C driver and
// the C++ subsystem meet here and nowhere else.
//
// The subsystem holds the boards (pb_board.h) and the two links the game's program connects to for its two serial
// lines (P-ROC's link, proc_link.h: one per line). It starts the game, when the machine gives it a set: the maker's
// program, a Linux program of its own, under VPMU's ELF host (elf_host.exe, beside the library; P-ROC's game
// starter, proc_game.h, which also suspends it while PinMAME pauses), its serial lines given to the host as
// VPMU_ELF_SERIAL. It is the library's child and ends with it.
//
// Switches are given as they are, closed or open. Outputs are as the boards drive them: a coil's strength now
// (percent), an RGB LED's colour, a GPIO output on or off, a servo's position.

#ifndef INC_PB_PUBLIC
#define INC_PB_PUBLIC

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*pb_log_fn)(const char *line);

/* a switch the boards fire a coil from themselves (pb_board.h's switch_rule): hold 1 keeps the coil's hold while
   the switch stays closed (a flipper) */
typedef struct { int sw, coil, hold; } pb_rule;

/* a stepper motor the boards drive on three GPIO outputs, and the switch its mechanism closes (pb_board.h's
   stepper_mech): a step as step falls while enable is on, outward while dir is on, over travel steps; the switch
   closed within in_zone steps of the in stop and out_zone of the out stop. A travel of 0 ends */
typedef struct { int gpio_enable, gpio_dir, gpio_step, travel, sw, in_zone, out_zone, start; } pb_stepper;

/* whose boards the game drives: Pinball Brothers' seven behind two lines (ttyACM0, ttyUSB0), or Heighway Pinball's
   four, a line each (ttyUSB0-3: pb_heighway.h). Heighway's boards fire no coils themselves, so they take no rules,
   and their steppers are their own */
enum { PB_BOARDS_PB = 0, PB_BOARDS_HEIGHWAY = 1 };

/* A set is a folder (or its zip) holding the machine's root filesystem as game/root/ (its /game, /lib, /usr...).
   What the game writes goes in the state folder's files/ by its path, VPMU's logs and temporary files in vpmu/. */
typedef struct {
	const char *set;      /* the set's folder, or where its zip is unpacked to; NULL: the boards and their links alone
	                         (a harness that starts the game itself) */
	const char *zip;      /* <set>.zip; NULL: none */
	const char *state;    /* the folder for what the game writes (PinMAME's nvram\<set>); NULL: the set's game\ */
	const char *older;    /* the state folder of the version this one updates; NULL: none. The first time the game
	                         starts, with no state of its own, it goes on from that one's scores and settings */
	const char *older2;   /* and of the version before that, taken when the first has none; NULL: none */
	const char *start;    /* the programs with their environment and arguments, as the cabinet starts them, " ; "
	                         between: "SDL_AUDIODRIVER=dsp /game/alien/pinprog ; ... /game/alien/vidprog -2" (each
	                         runs in its own folder, under a host of its own) */
	const char *screens;  /* the program's windows the host takes frames of, "1366x768 800x480"; NULL: none */
	const pb_rule *rules; /* the switches the boards fire coils from; a sw of -1 ends */
	const pb_stepper *steppers; /* the boards' steppers and their mechanisms; NULL: none */
	int boards;           /* PB_BOARDS_ */
	int firmware;         /* the firmware version PB's boards report, major << 8 | minor; 0: the model's own, 0.72 */
	int log_coils;        /* how many coil changes to log from the start (0: none) */
} pb_start_info;

void pb_pinmame_set_log(pb_log_fn log);
/* the boards powered, both links listening, and the game started when a set is given. 0 with the reason in error */
int pb_pinmame_start(const pb_start_info *info, char *error, int error_size);
/* the game stopped, the links closed, the boards off */
void pb_pinmame_stop(void);
/* 1 while the game runs or starts; 0 with the reason when not (or no game was started) */
int pb_pinmame_running(char *reason, int reason_size);
/* while the set's zip is unpacked (its first run): how far, 0-100; -1 otherwise */
int pb_pinmame_preparing(char *what, int what_size);
/* the program's window screen (0 the first), its newest frame scaled into dst as proc_pinmame_screen does */
int pb_pinmame_frame(int screen, unsigned int *dst, int dst_pitch, int width, int height);
/* the game's sound (pinprog's /dev/dsp, through VPMU's sound ring), from PinMAME's sound thread: frames frames of
   44.1 kHz stereo into left and right, silence where none is ready; 0 when no game plays (both untouched) */
int pb_pinmame_sound(short *left, short *right, int frames);
/* the address of each line (VPMU_ELF_SERIAL's form): "/dev/ttyACM0=tcp:...;/dev/ttyUSB0=tcp:..."; 0 when stopped */
int pb_pinmame_serial(char *buffer, int size);

/* the boards' I/O, from the machine's thread: the game's bytes in, the answers out, time on */
void pb_pinmame_pump(double now_ms);
/* a switch closed (1) or open; a change goes to the game and fires the boards' rule for it at once */
void pb_pinmame_set_switch(int number, int closed, double now_ms);
int pb_pinmame_switch(int number);

/* a coil 0-31: its strength now, percent (0: off); whether the game has configured or fired it */
unsigned pb_pinmame_coil(int number, double now_ms);
int pb_pinmame_coil_used(int number);
/* 1 while the game has play on (its flippers' rules live): the boards fire flippers, slings and jets */
int pb_pinmame_play(void);
/* an RGB LED 0-255: its colour into rgb[3]; 0 when the game has never set it (rgb black) */
int pb_pinmame_led(int number, unsigned char rgb[3]);
/* a GPIO output 0-31 (PinMAME shows 0-27 as solenoids 51-78; Alien: the tongue's stepper 6-8, flashers 16-23): on now */
int pb_pinmame_gpio(int number, double now_ms);
/* a servo 0-15: its position as the game last set it, -1 never */
int pb_pinmame_servo(int number);
/* a stepper (pb_start_info's steppers, 0 the first): steps from its in stop; -1 no such stepper */
int pb_pinmame_stepper(int number);
/* the switch a stepper's mechanism closes, -1 none: the machine shows it as the boards have it */
int pb_pinmame_stepper_switch(int number);

/* one line: both links, what went each way, the boards' counts */
void pb_pinmame_counters(char *buffer, int size);

#ifdef __cplusplus
}
#endif

#endif
