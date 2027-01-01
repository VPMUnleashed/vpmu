// license:BSD-3-Clause

/* PinMAME Spike 2 subsystem - the contract with PinMAME's half of the build

   As Spike 1's (src/spike1/spike1_public.h): the subsystem includes no PinMAME headers, and this
   plain C header is the one crossing between them, included by src/wpc/spike2.c and implemented
   by src/spike2/spike2_pinmame.cpp. Numbers are the factory manual's, from the title's own tables:
   Switch, Driver and Light Reference numbers, the CPU board's own inputs as 101 and up (its
   service buttons 109-112, the coin door interlock 123 on Aerosmith, 124 on Deadpool) */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* The emulated CPU's clock: PinMAME's MDRV_CPU_ADD and the subsystem's time base both use it */
#define SPIKE2_CPU_HZ 1000000000

/* The LCD */
#define SPIKE2_LCD_WIDTH  1360
#define SPIKE2_LCD_HEIGHT 768
/* The board's other display, where a title has one: Star Wars' playfield mini LCD by default,
   Stranger Things LE's projector, the screen in The Mandalorian's topper the largest */
#define SPIKE2_MINI_WIDTH  480
#define SPIKE2_MINI_HEIGHT 272
#define SPIKE2_PROJECTOR_WIDTH  848
#define SPIKE2_PROJECTOR_HEIGHT 480
#define SPIKE2_TOPPER_WIDTH  1280
#define SPIKE2_TOPPER_HEIGHT 800

/* One of the machine's files: its name in the ROM set, where the machine has it - a path on the
   root partition (Stern's dynamic linker and libraries are the board's own), or NULL for the
   title's game folder - and its bytes, which the caller keeps alive until spike2_pinmame_stop() */
typedef struct spike2_file
{
	const char *name;
	const char *path;
	const unsigned char *data;
	unsigned long long size;
} spike2_file;

/* Starts the machine from its files. game is the game folder's name (the program runs as
   /games/<game>/game); boards the optional boards this model has (bit n: node n), which answer
   the node bus as the title's own do; files are the ones PinMAME loaded as ROMs (the program, the node firmware,
   the libraries); set is the ROM set itself - its stored zip or its folder, a path on the host -
   from which the subsystem maps the rest (clips, scenes, image.bin) for the game to read on demand,
   or NULL when the files are all there is. nvram is the block spike2_pinmame_nvram() gave the last
   time, or NULL for a new machine (which opens Stern's Guided Setup). The LCD is drawn with ANGLE
   (OpenGL ES on Direct3D) from the directory SPIKE2_ANGLE names in the environment, else the one
   this library is in; without it the machine runs and the LCD stays dark. 0 on failure, with the
   reason */
int spike2_pinmame_start(const char *game, unsigned boards, const spike2_file *files, unsigned count, const char *set,
                         const unsigned char *nvram, unsigned nvram_size, char *error, unsigned error_size);
void spike2_pinmame_stop(void);

/* Translating ahead (spike2_cpu.h): the list of translated blocks kept from the machine's earlier runs, given before
   spike2_pinmame_start() (NULL or 0 for none), and the list to keep, taken the way spike2_pinmame_nvram() is: the
   size, copied to dst if it fits; 0 when there is none (translating ahead is off, or the machine is not running).
   It holds addresses, lengths and checksums, no code. spike2_pinmame_blocks_settled() is 1 once the passes that
   translate most of a given list are over: the caller keeps the list aside until then, so that a list that stops
   the machine is not used again */
void spike2_pinmame_set_blocks(const unsigned char *data, unsigned size);
unsigned spike2_pinmame_blocks(unsigned char *dst, unsigned capacity);
int spike2_pinmame_blocks_settled(void);

/* Where the subsystem's log goes besides stderr - PinMAME's own log under libpinmame, which VPX
   keeps: the start, the boards, the game's first LCD picture, a stop, NVRAM; with SPIKE2_LOG=1 in
   the environment everything. Called from the machine's thread */
void spike2_pinmame_set_log(void (*sink)(const char *line));

/* The LCD's size, before spike2_pinmame_start(): 1360x768 (SPIKE2_LCD_WIDTH x SPIKE2_LCD_HEIGHT,
   also the largest) unless the title's is smaller - James Bond 60th's playfield LCD is 800x480 */
void spike2_pinmame_set_lcd(unsigned width, unsigned height);
/* The other display's size, before spike2_pinmame_start(): 0, 0 for the default, 480x272; at most
   SPIKE2_TOPPER_WIDTH x SPIKE2_TOPPER_HEIGHT */
void spike2_pinmame_set_mini(unsigned width, unsigned height);
/* Before spike2_pinmame_start(): how many of a clip's pictures a thread of its own decodes before the
   game wants them (2 unless set), 0 for none - VPMU_VIDEO_AHEAD=<0-8> in the environment goes before it */
void spike2_pinmame_set_video_ahead(unsigned pictures);
/* 1 while the game program runs; when it has stopped, why, in reason */
int spike2_pinmame_running(char *reason, unsigned reason_size);

/* Runs the machine for `cycles` CPU cycles and returns the cycles used: all of them, also while
   every guest thread waits, so emulated time keeps PinMAME's pace */
int spike2_pinmame_run(int cycles);

/* The game program's memory, for a host that reads its variables (scores, settings: PinMAME's memory
   maps), from any thread while the machine runs: size bytes from the guest address on, copied into
   buffer. The bytes read, 0 when a page of the range is not mapped or no machine runs. A value the
   game is changing as it is read can come out half changed, as on any PinMAME machine */
unsigned spike2_pinmame_read_memory(unsigned address, unsigned char *buffer, unsigned size);

/* Everything the machine keeps across power cycles, as one block: the size it needs, copied into
   dst when it fits in capacity */
unsigned spike2_pinmame_nvram(unsigned char *dst, unsigned capacity);
/* Switches the machine off as the mains would: the game commits what it keeps in memory to its
   NVRAM files when the power distribution board reports the power gone. Call before taking the
   block; runs the machine for at most max_ms of emulated time. 1 when the game committed */
int spike2_pinmame_power_down(unsigned max_ms);

/* Switches: their numbers and names, the state they rest in, and a change */
int spike2_pinmame_switch(unsigned index, int *number, int *closed_at_rest, const char **name); /* 0 past the last */
int spike2_pinmame_find_switch(const char *name); /* the number of the switch so named, -1 if none */
void spike2_pinmame_set_switch(int number, int closed);
/* A steady wall clock in microseconds (it wraps; take differences): when the table changed a switch */
unsigned spike2_pinmame_wall_us(void);

/* Coils: their Driver Reference numbers and names, and a driver's level now (0-255): 0 while the
   coin door interlock is open, which takes the coils' 48 V away */
int spike2_pinmame_coil(unsigned index, int *number, const char **name); /* 0 past the last */
unsigned spike2_pinmame_coil_level(int number);
/* 1 while the coil's rule on its node board is on - a flipper's while the flippers are enabled */
int spike2_pinmame_coil_reflex_armed(int number);

/* LED channels (an RGB LED is three): each one's Light Reference number, its class bits and name,
   and its level now (0-255) */
unsigned spike2_pinmame_led_count(void);
int spike2_pinmame_led(unsigned index, int *number, int *kind, const char **name); /* 0 past the last */
unsigned spike2_pinmame_led_level(unsigned index);
/* 1 when the LED's board is there: the CPU board's own, or a node board this model answers for;
   an optional board's LEDs (a topper's, say) stay dark unless the model has it */
int spike2_pinmame_led_fitted(unsigned index);
int spike2_pinmame_led_board(unsigned index); /* its node board, -1 past the last */

/* A motor or stepper the boards run on their own: its position now and whether it moves */
int spike2_pinmame_motor(unsigned index, int *position, int *moving); /* 0 when there is none */
/* What that motor is - its board, its kind, what its position means, the switches that follow it -
   as text for a list of the machine's devices; 0 when there is none */
int spike2_pinmame_motor_info(unsigned index, char *text, unsigned size);

/* For that list too. The board address of a switch, a coil or an LED channel, by its index in the calls
   above, as the manuals' Switch, Driver and Light Reference tables and the game's own service menu print
   it: the node board, SW, DR or LP, and the position on that board ("8-DR-1"). 0 past the last */
int spike2_pinmame_switch_address(unsigned index, char *text, unsigned size);
int spike2_pinmame_coil_address(unsigned index, char *text, unsigned size);
int spike2_pinmame_led_address(unsigned index, char *text, unsigned size);
/* The motor (its index in spike2_pinmame_motor) whose toy the library moves by this coil or LED
   channel, -1 for none */
int spike2_pinmame_coil_motor(unsigned index);
int spike2_pinmame_led_motor(unsigned index);
/* 1 when this LED channel drives a motor rather than a light (spike2_devices::led_drives_motor): known
   once the game has set the motor up */
int spike2_pinmame_led_drives_motor(unsigned index);

/* The LCD: its latest picture as b,g,r,x bytes (little endian 0x00RRGGBB words, the fourth byte unused; its
   size as spike2_pinmame_set_lcd() set it, top row first) into bgra when it is not NULL; returns how many
   frames the game has shown, 0 before the first */
unsigned spike2_pinmame_lcd(unsigned char *bgra);
/* Borrowed on the emulation thread only, until the next machine step or stop.
   NULL before the first picture or if this is not the configured LCD size. */
const unsigned char *spike2_pinmame_lcd_view(unsigned width, unsigned height);

/* The board's other display, a title's playfield mini LCD (Star Wars), projector (Stranger
   Things LE) or topper's screen (The Mandalorian), its size as spike2_pinmame_set_mini() set it: as
   spike2_pinmame_lcd() and spike2_pinmame_lcd_view(); 0 while the game has shown it nothing */
unsigned spike2_pinmame_mini_lcd(unsigned char *bgra);
const unsigned char *spike2_pinmame_mini_lcd_view(unsigned width, unsigned height);

/* Batman 66's Villain Vision, a small screen on its own node board (an lcdnode) that shows stills it
   holds, by number: the still the game has it show now and its brightness (0-255); 0 while it shows
   none (or the title has no such board) */
int spike2_pinmame_tv(unsigned *still, unsigned *level);
/* Its picture: the stills come from a folder (<number>.ppm, binary PPM, any size), scaled to
   width x height; spike2_pinmame_tv_picture() writes the one shown now, dimmed by its brightness, as
   b,g,r,a bytes into bgra and returns 1, or 0 when there is nothing to show (black) */
void spike2_pinmame_set_tv(const char *folder, unsigned width, unsigned height);
unsigned spike2_pinmame_tv_picture(unsigned char *bgra);

/* The model the cabinet's identity record (EEPROM 0x50, bytes 0-51) names when the NVRAM has none,
   before spike2_pinmame_start(): Batman 66's "I0" for an LE; NULL or "" leaves the record blank */
void spike2_pinmame_set_model(const char *code);

/* The manual's coil numbers by name, before spike2_pinmame_start(), for an older version whose
   program has no table of them (Stranger Things 1.12.0, Batman 66 1.13.0): its parent set's, so a
   table made for the parent runs it. A program with the table keeps its own. NULL or 0: none */
typedef struct { const char *name; int number; } spike2_coil_number;
void spike2_pinmame_set_coil_numbers(const spike2_coil_number *numbers, unsigned count);

/* The host memory the machine's guest holds, in MB, and how much of that is pages of the set's
   files copied in as the game touched them (the rest of the set stays on disk, mapped) */
void spike2_pinmame_memory(unsigned *held_mb, unsigned *from_files_mb);

/* The host's time spike2_pinmame_run() has taken, in ns, and how much of it went into getting the clips'
   pictures, both since the library was loaded: for the log's speed line */
void spike2_pinmame_work(unsigned long long *run_ns, unsigned long long *pictures_ns);

/* For the log's heartbeat: the process's private memory, the guest's threads, what the clip
   pipelines hold (one line of text) */
void spike2_pinmame_counters(char *dst, unsigned size);

/* For the log's heartbeat: each switch's closures the boards showed the game since the last call,
   as "number x count" pairs ("46x40 53x2"), or "none" */
void spike2_pinmame_switch_tally(char *dst, unsigned size);

/* Sound: 16-bit stereo at spike2_pinmame_audio_rate(); takes up to frames frames, interleaved
   left/right, and returns how many it took */
unsigned spike2_pinmame_audio_rate(void);
unsigned spike2_pinmame_audio(short *dst, unsigned frames);

#ifdef __cplusplus
}
#endif
