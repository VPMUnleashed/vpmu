// license:BSD-3-Clause

// PinMAME Spooky subsystem - what the driver (src/wpc/spooky.c) calls. C linkage, so the C driver
// and the C++ subsystem meet here and nowhere else.
//
// The subsystem holds the game's playfield board - the Warden (spooky_warden.h) or the PinHeck
// (spooky_pinheck.h) - a loopback link the game's host process connects to, and that process: the game,
// as Spooky ships it, under our Unity host (spooky_host.exe, beside the library), started as a child of
// this one and stopped with it.

#ifndef INC_SPOOKY_PUBLIC
#define INC_SPOOKY_PUBLIC

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*spooky_log_fn)(const char *line);

/* A set is a folder or <set>.zip (stored, as the ROM builder writes it). It holds the game's files as the
   cabinet has them below /game/code (game/code/...) and Unity's player for each system that is not the
   game's own, below player/<system>/: for Windows player/windows/ (UnityPlayer.dll, MonoBleedingEdge/,
   Managed/ - the Windows base class library). Spooky's games are Linux builds: Linux runs the game's own
   player, and macOS's will be player/macos/. One zip serves every system. On Windows a zip that stores every file
   (as the ROM builder writes it) runs as it is, read where it lies: nothing is unpacked, and Unity's player is
   copied once out of it to beside VPMU. Elsewhere, and for a zip that compresses its files, the zip is unpacked
   once into the folder beside it, which a mark file ties to that zip; a changed zip is unpacked again. A folder
   with no mark is the user's own and is used as it is. What the game writes (its /game but code/) goes in the state folder. */
typedef struct {
	const char *set;        /* the set's folder, or where a zip is unpacked to: <roms>\<set> */
	const char *zip;        /* <set>.zip, or NULL */
	const char *state;      /* the folder for what the game writes (PinMAME's nvram\<set>); NULL: the set's game\ */
	const char *player;     /* the game's own player folder below /game (code/uptest), main_Data's */
	const char *folders;    /* the cabinet's folders below /game the game writes in, space-separated: made when not there.
	                           One in code/ (Scooby-Doo's code/config) is the state folder's too, not the set's */
	int width, height;      /* the game's window */
	int fullscreen;
	const char *unity_args; /* more for Unity's command line, or NULL */
	const char *second;     /* a second program of the game's, for a display of its own (Scooby-Doo's topper): its folder
	                           below /game and its name, "code/uptest/topper/topper"; NULL: none. It starts once the game
	                           opens the line to it (loaded by then: the two do not read the disk at once) and stops
	                           with the game, which goes on without it */
	const char *second_line; /* the serial line between the two, "/dev/sd_main=/dev/sd_topper": the game's end, the
	                           program's (on the cabinet a bridge of two pseudo-terminals) */
	int second_width, second_height; /* its window */
	const char *shell;      /* what the cabinet's shell answers the game: "text in the command=answer;...", or NULL. The
	                           game's shell commands are never run; any other gets no answer and success */
	const char *unity;      /* the Unity version the game was made with (2022.3.6f1): on Windows its player is kept once
	                           beside VPMU, in unity\<version>\, and a set that holds none is run with that one */
	const char *loaded;     /* a text of the line the game logs once it has loaded (Evil Dead's "Load complete"): while it
	                           loads, its frames run at the host's loading rate (240 a second), not the slower one it asks
	                           for, as a game that loads a file a frame loads that much faster. NULL: its own rate */
	const char *board;      /* the game's playfield board: NULL the Warden (/dev/WARDEN, paced at its line rate), "pinheck"
	                           the PinHeck (/dev/pinheck, USB: unpaced) */
	int board_title;        /* the PinHeck's: the game its flash names (0 Halloween, 1 Ultraman) */
	int snake;              /* the Warden's: Beetlejuice's snake topper is on it (spooky_pinmame_topper_line) */
	const char *seed;       /* files the game needs in the state folder before its first boot, from the set's game/:
	                           "target=source ...", space-separated ("highscores.config=code/config/default_highscores.config").
	                           One there already is kept. NULL: none */
	const char *first;      /* a file of the game's settings its state folder starts with, so that a part of the machine VPMU has
	                           is on from the first boot: "target=its text" ("game_settings/mech_settings.json={...}"). One
	                           there already is the player's, and is kept. NULL: none */
	const char *godot;      /* a game on Godot (Looney Tunes): the engine's version (4.1.2). Its set's zip is its pack, which
	                           the official Godot of that version runs (godot\<version>\ beside VPMU, with vpmu_fast_gd.dll
	                           for the class its board opens through). Windows; NULL: a Unity game */
	const char *port;       /* the name the game opens its board by, where it is not /dev/WARDEN (Looney Tunes on Windows:
	                           COM3); NULL: the board's own */
	const char *kit;        /* the light kit, a board of its own (spooky_kit.h): "the device the game opens it by=its firmware",
	                           the firmware a file of the set's game/ ("/dev/spookynano=code/uptest/speaker_kit.hex"). The game
	                           finds the device, and the firmware gone, as once a cabinet has put it on the board. NULL: none */
	const char *speech;     /* the game listens to its player through a program of the cabinet's, which it connects to: "the port
	                           on 127.0.0.1=the file of the state folder with the phrases it knows=more of them;...". VPMU's
	                           own is started for it then, on this computer's microphone (Windows; host/spooky_listen.h). NULL: none, and the
	                           game finds nobody at that port */
	const char *kit_chains; /* its LEDs, in the order VPMU numbers them: "pin:LEDs:order on the wire ..." ("6:84:grb 5:26:grb") */
} spooky_start_info;

void spooky_pinmame_set_log(spooky_log_fn log);
/* the board powered, the link open and the game started. 0 with the reason in error when not */
int spooky_pinmame_start(const spooky_start_info *info, char *error, int error_size);
/* the game stopped (it is the child's job: nothing of it outlives the machine), the link closed */
void spooky_pinmame_stop(void);
/* 1 while the game process runs, or while the set is unpacked before it; the reason it does not in reason */
int spooky_pinmame_running(char *reason, int reason_size);
/* while a zip set is unpacked: how far, 0-100, and what in a few words; -1 otherwise */
int spooky_pinmame_preparing(char *what, int what_size);
/* what the game plays, frames of 44.1 kHz stereo, from PinMAME's sound thread; 0: none (left and right untouched) */
int spooky_pinmame_sound(short *left, short *right, int frames);

/* the board's I/O, from the machine's thread: the game's bytes in, the board's out, time on */
void spooky_pinmame_pump(double now_ms);
void spooky_pinmame_set_switch(int number, int active, double now_ms);
unsigned spooky_pinmame_output(int number);     /* 0-255 */
int spooky_pinmame_output_used(int number);
int spooky_pinmame_servo(int number);           /* the output's servo angle, -1 for none */
int spooky_pinmame_servo360(int number);        /* a continuous servo's value, -1 for none */
int spooky_pinmame_stepper_mm(void);
int spooky_pinmame_number_sign(void);           /* the number the sign shows (0-99), -1 when it is off or not there */
int spooky_pinmame_led_count(void);
void spooky_pinmame_led(int index, unsigned char rgb[3], double now_ms);
int spooky_pinmame_topper_line(int k);         /* 1 while the game has the snake's k-th line on: head, right eye, left eye, tail */
int spooky_pinmame_cabinet_lights(void);
void spooky_pinmame_kit_led(int index, unsigned char rgb[3]); /* the light kit's, from 0; black where it is not there */
int spooky_pinmame_kit_show(void);                   /* the show a kit without its firmware was asked for last; 0: none */
int spooky_pinmame_flippers_enabled(void);
int spooky_pinmame_autocoils_on(void);          /* 1 while the board has a coil to fire from a switch by itself (slingshots) */
/* the k-th flipper rule the game put on the board (0-7): 1 and its switches and coils, 0 for none */
int spooky_pinmame_flipper_rule(int k, int *button, int *high, int *low, int *eos);
/* a screen, from the machine's thread - 0: the game's LCD, 1: its second program's, a quarter turn counter-clockwise
   from its window (that LCD stands upright): its newest frame scaled into dst, width x height 32-bit pixels
   (0x00RRGGBB, PinMAME's 32-bit colour), rows dst_pitch pixels apart, top first. 1: a new frame is in dst;
   0: none new, dst untouched; -1: none yet, or one written over while read (dropped; dst may hold part) */
int spooky_pinmame_screen(int screen, unsigned int *dst, int dst_pitch, int width, int height);
/* one line: the link, what went each way, the board's counts */
void spooky_pinmame_counters(char *buffer, int size);

#ifdef __cplusplus
}
#endif

#endif
