// license:BSD-3-Clause

// VPMU's P-ROC subsystem - what a machine driver calls. C linkage, so a C driver and the C++ subsystem meet
// here and nowhere else.
//
// The subsystem holds the board (proc_board.h: a P-ROC or P3-ROC with what the game reaches through it, PD-LED
// boards and the I2C bus) and the link the game's process connects to (proc_link.h). The game finds the link by
// the address proc_pinmame_link() gives, set for it as VPMU_PROC_LINK; our stand-in for the USB chip's library
// carries libpinproc's bytes over it.
//
// It also starts the game, when the machine gives it a set (proc_game.h): the game's display first, under VPMU's
// Unity host (spooky_host, beside the library), then, once the display listens, the game under VPMU's Python host
// (proc_host.py, beside the library, with pinproc.pyd and VPMU's ftd2xx.dll there too). Both are the library's
// children and end with it.
//
// Switches are given as they are wired: closed is closed, whatever the game makes of it (an NC opto at rest is
// closed). Outputs are as the board drives them: a driver on or off now, how much of the time it is on, a PD-LED
// output's brightness as the game sent it, a servo's pulse width.

#ifndef INC_PROC_PUBLIC
#define INC_PROC_PUBLIC

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*proc_log_fn)(const char *line);

/* A set is a folder holding the game's files as the cabinet has them below /game/code (game/code/...), and the
   platform pieces for each system below player/<system>/, from their makers: for Windows, Unity's player for a
   Unity display in player/windows/ (UnityPlayer.dll, MonoBleedingEdge/), and Python with the packages the game
   imports in player/windows/python/ (python.exe, python27.dll, Lib/ with them in Lib/site-packages/, DLLs/, and
   SDL2's DLLs in sdl2/ for PySDL2). What the game writes - its /game but code/, and what it writes in code/,
   which the host puts in the state folder's code/ - goes in the state folder; VPMU's logs and temporary files in
   vpmu/ there. */
typedef struct {
	int p_roc;         /* 1: a P-ROC; 0: a P3-ROC */
	int log_drivers;   /* how many driver changes to log from the start (0: none); rules' changes and the
	                      watchdog are logged regardless, the first few of each */
	/* the game: NULL set for the board and its link alone (a harness that starts the game itself) */
	const char *set;      /* the set's folder, or where its zip is unpacked to: <roms>\<set> */
	const char *zip;      /* <set>.zip, unpacked once into that folder (a changed zip again); NULL: none */
	const char *state;    /* the folder for what the game writes (PinMAME's nvram\<set>); NULL: the set's game\ */
	const char *start;    /* the game's start in its code folder, module:function:argument (ACGame:run_proc_game:ACGame) */
	const char *display;  /* its Unity display's folder below code/ (uptest); NULL: none */
	int display_port;     /* where the game reaches the display (127.0.0.1): the game starts once it listens; 0: at once */
	int width, height;    /* the display's window */
	const char *folders;  /* the cabinet's folders below /game the game writes in, space-separated: made when missing */
	const char *code;     /* the cabinet's folder below /game the game is in, game/<code>/ in the set (Houdini's
	                         /game/houdini); NULL: code */
	const char *screens;  /* a game that draws its own windows (PySDL2) instead of a display program: their sizes,
	                         "1366x768 640x480"; the host takes each frame as the game shows it, the first on
	                         PinMAME's screen. NULL: none */
	const char *config;   /* the cabinet's own settings file, which the game reads before the one in its update, made
	                         at the first boot from that one: "<file below /game>=<file below the code folder>;
	                         <key.path>=<YAML value>;...", an empty value leaving the key out. NULL: none */
	const char *unity;    /* the display's Unity version ("2019.3.0b10"): on Windows such a set runs from its zip as it is,
	                         Unity's player once beside VPMU in unity/<version>/. NULL: its zip is unpacked */
	int wpc;              /* 1: the board is a Williams WPC machine's (its setting libpinproc reads); 0: Stern's or PDB */
	int helmet;           /* 1 (a WPC machine): Bride of Pinbot's helmet, a shift register on C25 (data) and C26 (clock) */
	int fpga;             /* the board's FPGA version, version << 16 | revision, as the cabinet's (its switch events'
	                         layout follows it); 0: 2.6 */
	const char *python;   /* the game's Python, VPMU's own beside the library: "3.14" in python3.14/; NULL: Python 2.7
	                         in python/. Linux: the set's own, of that version (player/linux/python/) */
	const char *display_version; /* the version of the maker's display program the game is made for: VPMU's display greets
	                         the game with it and draws as it does ("1.7.1": a text's lines aligned as the text is);
	                         NULL: 1.1.3, Hot Wheels' (every line from the text's left) */
	const char *display_program; /* the maker's display program in the set ("/apiav": game/apiav): on Windows it draws and
	                         plays, under elf_host.exe, as long as it runs; VPMU's display does when it does not. NULL:
	                         VPMU's display */
} proc_start_info;

void proc_pinmame_set_log(proc_log_fn log);
/* the board powered and the link listening, and the game started when a set is given. 0 with the reason in
   error when not */
int proc_pinmame_start(const proc_start_info *info, char *error, int error_size);
/* the game stopped, the link closed, the board off */
void proc_pinmame_stop(void);
/* 1 while the game runs or starts; 0 with the reason when not (or no game was started) */
int proc_pinmame_running(char *reason, int reason_size);
/* while the set's zip is unpacked (its first run): how far, 0-100, and what in a few words; -1 otherwise */
int proc_pinmame_preparing(char *what, int what_size);
/* the game's display, from the machine's thread: its newest frame scaled into dst, width x height 32-bit pixels
   (0x00RRGGBB), rows dst_pitch pixels apart, top first. 1: a new frame is in dst; 0: none new, dst untouched;
   -1: none yet, or one written over while read (dropped) */
int proc_pinmame_frame(unsigned int *dst, int dst_pitch, int width, int height);
/* the same for another of a game's own windows (proc_start_info.screens): screen 1 is the second */
int proc_pinmame_screen(int screen, unsigned int *dst, int dst_pitch, int width, int height);
/* the game's sound when VPMU plays it (a display program's, as Hot Wheels' is), from the machine's sound: frames
   frames of 44.1 kHz stereo into left and right. 1: written; 0: none plays, left and right untouched */
int proc_pinmame_sound(short *left, short *right, int frames);
/* the address the game's side is given (VPMU_PROC_LINK): "tcp:127.0.0.1:<port>#<token>"; 0 when stopped */
int proc_pinmame_link(char *buffer, int size);

/* the board's I/O, from the machine's thread: the game's bytes in, the board's answers out, time on */
void proc_pinmame_pump(double now_ms);
/* a switch as it is wired; a change goes to the game (when its rules ask) and fires its rules at once */
void proc_pinmame_set_switch(int number, int closed, double now_ms);
int proc_pinmame_switch(int number);
/* 1: the game's rules on a switch change this driver when the switch closes (closed 1) or opens. A game's
   flipper rules show this way: on while a ball is in play, off at a drain, a tilt and the game's end */
int proc_pinmame_rule_drives(int number, int closed, int driver);

/* drivers 0-255: on now (1/0), on for this much of the time (0-255: patter's duty; else 0 or 255), and
   whether the game has set it since the start */
int proc_pinmame_driver(int number, double now_ms);
unsigned proc_pinmame_driver_level(int number, double now_ms);
int proc_pinmame_driver_used(int number);
/* driver 0-255 is a plain pulse (no patter, no schedule) that the board's clock ended after since_ms and by now_ms */
int proc_pinmame_pulse_ended(int number, double since_ms, double now_ms);
/* a stepper's step input: the times driver 0-255 turned on since the start, or the rising edges on the aux port's
   data line 0-7 (the program the game runs there), a fraction of a pass while one runs */
double proc_pinmame_driver_rises(int number, double now_ms);
double proc_pinmame_aux_rises(int line, double now_ms);
/* a WPC title's helmet (Bride of Pinbot's, proc_start_info.helmet): its shift register, a bit each time C26 turned
   on, 1 if C25 was on then, the newest bit 0; 0 while nothing was clocked in */
int proc_pinmame_wpc_helmet(unsigned long long *bits);
/* a PD-LED output (board address 0-63, output 0-255): its brightness now, 0-255; -1 when the game has never
   written to that board */
int proc_pinmame_pdled(int board, int output, double now_ms);
/* a servo on a PCA9685 channel of the P3-ROC's I2C bus (device 0x40-0x7f, channel 0-15): the pulse width in
   microseconds it was last driven with, which is where it sits (-1: never driven). Games power a servo down once
   it has moved; powered says whether it gets pulses now (may be NULL) */
int proc_pinmame_servo_us(int device, int channel, int *powered);
/* an LED on a PCA9685 channel of the P3-ROC's I2C bus (device 0x40-0x7f, channel 0-15): how much it lights, its
   PWM on-time in counts of the 4096-count cycle (0-4096); -1 before the game has written to that chip */
int proc_pinmame_led(int device, int channel);
/* Alice Cooper's topper, a board on a serial line of its own that takes commands of three letters and answers none. Its
   firmware, which has the lights' pictures, is not in the update: a table gets what the game asked for last. Part 0,
   the lights:
     1 MAD normal, 10-19 M0D-M9D the monsters (Frankenstein's, Ethyl, Igor, the vampire, Alice, the wolf, the zombie, the
     insect, the pi-creature, BDB), 20 ARC and 21 ADD arcs, 22 BLD blood, 23 C1W filled red, 24 FAR a strobe, 25 CIS the
     strobe on, 26 C0S off, 27 CSS the electrodes, 28 SWT a strobe both ways, 29 TAR the theatre, 30 RON the rainbow, 31 ROF
     it (or the magnet) off, 32 MON the magnet on
   part 1, the brain: 1 left, 2 centre, 3 right (BRL, BRC, BRR), 4-6 the same, shaken (SBL, SBC, SBR); part 2, the wiper: 0-9
   where it stands (W0W-W9W), 10 shaken (SHK); part 3: the commands so far, for one that repeats. -1 before the first
   command to a part, 0 for a machine whose game has opened no such line */
int proc_pinmame_topper(int part);
/* 1 while the watchdog has run out (the game stopped tickling it: every driver is off) */
int proc_pinmame_watchdog_expired(void);

/* The original game that a game's menu offers (proc_original.h): the game's process asks for it on the link and waits.
   A new ask, once, as "<rom> <its zip in the set, or -> <ms Start is held to end it>" (1, or 0 for none); whether the
   game still waits; the answer, which ends its wait; and a line for it meanwhile (the original game's display) */
int proc_pinmame_original_take(char *what, int what_size);
int proc_pinmame_original_waiting(void);
void proc_pinmame_original_end(int code);
void proc_pinmame_original_send(const char *line);
/* the set's folder (proc_start_info.set): 1, or 0 when none was given */
int proc_pinmame_set_folder(char *set, int set_size);

/* one line: the link, what went each way, the board's counts */
void proc_pinmame_counters(char *buffer, int size);

#ifdef __cplusplus
}
#endif

#endif
