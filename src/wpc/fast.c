// license:BSD-3-Clause

/************************************************************************************************
  The PC games on FAST Pinball's boards: Barrels of Fun's (Labyrinth, Dune, Winchester Mystery House), Haggis
  Pinball's MPF game (Fathom Revisited), and Pinball Brothers' Predator, the maker's own Linux programs; and HEXA
  Pinball's MPF games (The 3 Musketeers, Space Hunt), on a board of another kind, which speaks LISY

  A Godot game (Barrels of Fun's): the game is a Godot program for Linux on a PC in the cabinet; it drives the
  playfield through a FAST Neuron controller (its NET bus: the I/O loop, switches and drivers; its EXP bus: LEDs
  and servos) and draws its own screens and plays its own sound. src/fast runs it as its maker ships it: its
  Godot pack on the official Godot of the game's version for Windows, which VPMU's ROM builder puts once
  beside this library (godot/<version>/), with our extension (vpmu_fast_gd.dll, beside this library) for the
  one class of its engine's own, SerialPort, whose ports are the board's links. The board is src/fast's model of
  the Neuron and its boards (fast_board.h), which this driver connects to PinMAME. The game draws all its screens
  in one window, which the extension keeps out of sight and takes each picture of: PinMAME's screen shows them,
  each of the game's screens a display of its own (fast_video). The game keeps its settings, audits and high
  scores in its user data, below PinMAME's nvram/<set>/.

  A Godot game's set is <set>.zip on PinMAME's ROM path: the game's program from its update as its maker ships
  it, stored, which the ROM builder ends with a pack trailer so that Godot opens the zip itself as the game's pack.
  Nothing is unpacked. The program (the game's engine for Linux, its pack at its end) is too large to load as a
  ROM, so the driver checks it by its entry in the zip's directory: its name, size and CRC. (The update's other
  files, the cabinet's updater, are in no set.) Dune's and Winchester's: the pack alone, without the maker's engine.

  An MPF game (Fathom Revisited): the game is MPF and MPF-MC (Python) in the game's machine folder, as its maker
  ships it; src/fast runs it on the MPF of the game's version from VPMU's kit beside this library (mpf/<version>/),
  with our serial port handler (mpf/vpmu_fast_link) for the board's links and a config file of ours, read after the
  game's. Its buses are NET, the legacy RGB bus (its LEDs) and the SEG bus (its segment displays). A set is
  <set>.zip on PinMAME's ROM path: the game's machine folder as its maker ships it, stored, its folders' entries
  too. MPF and MPF-MC run from it as it is, nothing unpacked (mpf/vpmu_set_zip.py, mpf/vpmu_mpf_zip.dll). The
  driver checks it by one file the row names, by its entry in the zip's directory (its name, size and CRC). A
  folder <set> of the user's own on the ROM path is used in its place, as it is, checked by that file (its size and
  CRC). The game keeps its audits, settings and high scores below PinMAME's nvram/<set>/vpmu/data/, what it would
  write in its machine folder in vpmu/zip/ there: never in the set. MPF-MC draws the game's screens in one window,
  which our launcher keeps out of sight and takes each picture of, as the extension does a Godot game's: PinMAME's
  screen shows them below the segment displays.

  A LISY board's MPF game (HEXA Pinball's): as Fathom, on the MPF of its version, but its config is MPF's production
  bundles, not YAML files (mpf/vpmu_mpf_bundle.py reads them with our settings over them), its maker's changed MPF files are in
  its set and are used in place of the kit's, and its one bus is the LISY board's (lisy_board.h). The set is the maker's update
  as the machine has it. The PinMAME numbers are at its rows, below.

  A program game (Predator): the maker's own Linux programs, as shipped, under VPMU's ELF host (elf_host.exe,
  beside this library), as Pinball Brothers' Alien (pb.c): the game with its rules and sound, and the program that
  draws its screen. Its two serial lines, /dev/ttyACM0 and 1, are the board's NET and EXP. The set is <set>.zip or a
  folder <set>/ of the user's own: the machine's root as game/root/. What the game writes goes in nvram/<set>/files by
  its path, the host's logs in nvram/<set>/vpmu. Its sound is PinMAME's. In builds with P-ROC's subsystem only.

  PinMAME numbers are the game's own (FAST's: its switch, driver and servo numbers):
    switches 0-103    the I/O loop's switches, as the game sees them: active is a ball on it, a button in, an
                      opto's beam broken (the board keeps the line the way round the game sets it, so a
                      table sets them as the game names them). The title's flipper buttons and EOS switches
                      sit in PinMAME's flipper column, so the flipper keys reach them. The mech board's own switches
                      (Dune's 49-52, Winchester's 96-102) are among them, by the game's numbers too
    solenoids 1-32    drivers 0-31, as driver + 1
    solenoids 51-72   drivers 32-53
    solenoids 73-80   the mech board's magnets, coils and flashers, as each game's list below has them; a
                      program game's DC motors and shaker, on while they run
    lamps 1-960       the RGB LEDs' channels, by board: LED k on the Neuron's own (EXP 48, k 0-63) is lamps
                      3k+1, 3k+2, 3k+3 (red, green, blue); LED k on the second board (b4, k 0-127) is lamps
                      193+3k, 194+3k, 195+3k; LED k on the topper's (b5, k 0-127) is lamps 577+3k, 578+3k,
                      579+3k. That is Labyrinth's. A machine with the legacy RGB bus
                      (Fathom) has its LEDs instead: LED k (k 0-255) is lamps 3k+1, 3k+2, 3k+3
    lamps 1-2304      Dune's and Winchester's six LED boards, 128 LEDs (384 lamps) each: 48 from lamp 1, b4 from
                      385, 84 from 769, its breakout 841 from 1153, 86 from 1537, its breakout 861 from 1921: LED k
                      is the board's first + 3k, 3k+1, 3k+2. The game's groups of LEDs light the LEDs they hold.
                      Predator's three, 48, b4 and d0, likewise: from lamp 1, 385 and 769
    mech 0-7          the second board's servos (b4), 8-15 the topper's: their position, 0-255; -1 before
                      the game set one
    mech 16-17        the mech board's steppers (Dune: 16 the worm's body, 17 its mouth; Winchester: 16 the hall's
                      turntable): where the game last sent it, in tenths of its own units (degrees)
    segments          the SEG bus's displays, as FAST numbers their digits: display d's digit k (from the left) is
                      digit 7d+k, 7 segments and a comma (a point the game sets lights the comma)
  Drivers and LEDs are levels: modulated outputs hold them as 0-1, the solenoid and lamp bits say whether
  they are on at all. The board drives nothing until the game feeds its watchdog.
************************************************************************************************/

#include "driver.h"
#include "core.h"
#include "cpuintrf.h"
#include "usrintrf.h"
#include "unzip.h"
#include "fast.h"
#include "../fast/fast_public.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if HAS_FAST

#define FAST_CPU_HZ       1000000
#define FAST_IO_HZ        1000      /* the board's I/O every millisecond */
#define FAST_SWITCHES     104       /* 96 on: PinMAME's first custom column */
#define FAST_DRIVERS      54        /* 0-31 solenoids 1-32, 32-53 the custom ones 51-72 */
#define FAST_FIRSTCUSTSOL CORE_FIRSTCUSTSOL
#define FAST_NCUSTSOLS    (FAST_DRIVERS - 32)
#define FAST_MECHOUTS     8         /* the mech board's coils, magnets and flashers: solenoids 73-80 */
#define FAST_OUTPUTS      (FAST_DRIVERS + FAST_MECHOUTS)   /* output n: driver n, then the mech board's */
#define FAST_COILSHOW_MS  40.0      /* the least time a pulse shows to a table (fast_sync_coils) */
#define FAST_LAMPS        (3 * (64 + 128 + 128))   /* Labyrinth's: the Neuron's own LEDs, the playfield's board, the topper's */
#define FAST_LAMPS6       (3 * 6 * 128)            /* Dune's and Winchester's six boards */
#define FAST_SERVOS       16        /* mechs 0-15 */
#define FAST_MECHS        18        /* and the mech board's two steppers */
#define FAST_SEGDIGITS    7         /* a SEG display's digits at most: display d's digits are 7d on (FAST's own numbers) */
#define FAST_WIDTH        1280      /* Labyrinth: PinMAME's screen holds its two screens, one below the other */
#define FAST_HEIGHT0      720       /* its score screen (ScoreView's) */
#define FAST_HEIGHT1      390       /* and the playfield's (the table's) */
#define FAST_LCDW         1280      /* Fathom: each of the apron's two screens (MPF-MC's window holds both, side by side) */
#define FAST_LCDH         480
#define FAST_LCDTOP       112       /* PinMAME's screen shows them below its segment displays (the core draws those in 105 rows) */
#define FAST_FATHOMW      (2 * FAST_LCDW)
#define FAST_FATHOMH      (FAST_LCDTOP + FAST_LCDH)

/* A title's switch numbers PinMAME's keys reach and its flippers' drivers */
typedef struct {
  int flip[8];     /* left button, right button, left EOS, right EOS, then the same for the upper flippers (-1: none) */
  int coin, start, launch, tilt;
  int menu[4];     /* back, minus (down), plus (up), select (enter) */
} fast_tSwitches;

typedef struct {
  core_tGameData core;
  const char *machine;   /* its boards (fast_public.h) */
  const char *godot;     /* the Godot version the game was made with: its official engine is kept once beside VPMU */
  const char *mpf;       /* an MPF game instead: its MPF version, whose kit is kept once beside VPMU (NULL: a Godot game) */
  int width, height;     /* the game's window */
  int screens;
  fast_rect screen[2];   /* its screens: rectangles of its window (the layout's CORE_VIDEO entries: where PinMAME shows them) */
  fast_tSwitches sw;
  int flipCoil[4][2];    /* the lower left, lower right, upper right and upper left flippers' drivers: main, hold (-1: none) */
  const char *rest;      /* switches the machine starts active, space-separated: those active at rest (a table may change them) */
  struct { const char *name; UINT32 size, crc; } program;   /* the game's program in the set, its pack at its end; an MPF
                                                               game's file in its machine folder that tells its version */
  int leds[7];           /* the LEDs of each expansion board that are lamps, in the board model's order (0: no more) */
  struct { char kind; int id; } mechOut[FAST_MECHOUTS];   /* the mech board's outputs that are solenoids 73 on: 'C' a coil,
                                                             'M' a magnet, 'F' a flasher, by its own ids (kind 0: none);
                                                             or a DC motor of the EXP boards, 8 x board + motor: 'D' on
                                                             while it runs forward, 'R' back */
  const char *start;     /* a program game: its programs as the cabinet starts them (fast_public.h); NULL for the others */
  const char *windows;   /* and its windows, a screen each */
  int bundle;            /* an MPF game whose maker ships its config as MPF's production bundles (fast_public.h) */
  const char *first;     /* a Godot game: the settings it starts with, "file=text" (fast_public.h); NULL: the game's own */
} fast_tGameData;

static const fast_tGameData *fast_game(void) { return (const fast_tGameData *)core_gameData; }

static struct {
  int running, warned;
  UINT8 swState[FAST_SWITCHES];
  UINT32 swSeen[FAST_SWITCHES];
  UINT8 swAgain[FAST_SWITCHES];
  int mech[FAST_MECHS];
  UINT32 coilPulses[FAST_OUTPUTS];
  UINT8 coilWasOn[FAST_OUTPUTS];
  UINT8 coilLevel[FAST_OUTPUTS];     /* the level PinMAME shows: the board's, a pulse held on */
  double coilShowUntil[FAST_OUTPUTS];
  unsigned frames;
  int shown[2];                      /* the screens have had a picture of the game's */
} locals;

#ifdef LIBPINMAME
extern void libpinmame_log_info(const char *format, ...);
static void fast_log(const char *line) { libpinmame_log_info("FAST: %s", line); }
#else
static void fast_log(const char *line) { logerror("FAST: %s\n", line); }
#endif

static double fast_now(void) { return timer_get_time() * 1000.0; }

/*-------------------------------------------------
/  the CPU: the clock for the board's I/O
/-------------------------------------------------*/
int fastcpu_ICount;

void fastcpu_init(void) {}
void fastcpu_reset(void *param) { (void)param; }
void fastcpu_exit(void) {}

int fastcpu_execute(int cycles)
{
  fastcpu_ICount = 0;
  return cycles;
}

/* cpuintrf_init_cpu() refuses a CPU without a context, though this one has none */
unsigned fastcpu_get_context(void *dst) { (void)dst; return sizeof(void *); }
void fastcpu_set_context(void *src) { (void)src; }
unsigned fastcpu_get_reg(int regnum) { (void)regnum; return 0; }
void fastcpu_set_reg(int regnum, unsigned val) { (void)regnum; (void)val; }
void fastcpu_set_irq_line(int irqline, int state) { (void)irqline; (void)state; }
void fastcpu_set_irq_callback(int (*callback)(int irqline)) { (void)callback; }

const char *fastcpu_info(void *context, int regnum)
{
  (void)context;
  switch (regnum) {
  case CPU_INFO_NAME: return "FAST";
  case CPU_INFO_FAMILY: return "PC (the game's own process)";
  case CPU_INFO_VERSION: return "1.0";
  case CPU_INFO_FILE: return __FILE__;
  case CPU_INFO_CREDITS: return "the FAST Neuron's model";
  }
  return "";
}

unsigned fastcpu_dasm(char *buffer, unsigned pc) { (void)pc; strcpy(buffer, "???"); return 4; }

static MEMORY_READ32_START(fast_readmem)
  { 0x00000000, 0x00000003, MRA32_NOP },
MEMORY_END

static MEMORY_WRITE32_START(fast_writemem)
  { 0x00000000, 0x00000003, MWA32_NOP },
MEMORY_END

/*-------------------------------------------------
/  switch numbers <-> PinMAME's matrix (12 columns of 8, and the first custom one)
/    0-103 matrix entries 0-103, except that the title's flipper switches and the numbers 88-95
/          trade places: the flipper switches go to column 11, PinMAME's flipper column. A flipper switch may be
/          one of 88-95 itself (The 3 Musketeers' buttons are 88 and 89): a number put out of its entry takes the one
/          left free at the end of the chain, so each still has an entry of its own
/-------------------------------------------------*/
static int fast_flipSlot(int k)
{
  static const int slot[8] = { 3, 1, 2, 0, 7, 5, 6, 4 }; /* entry 88 + k holds flip[slot[k]] */
  return fast_game()->sw.flip[slot[k]];
}

/* the entry of column 11 a flipper switch has, -1 for any other switch */
static int fast_flipEntry(int n)
{
  int k;
  for (k = 0; k < 8; k++) if (n >= 0 && n == fast_flipSlot(k)) return 88 + k;
  return -1;
}

/* the flipper switch an entry of column 11 has, -1 for none */
static int fast_entryFlip(int m) { return m >= 88 && m < 96 ? fast_flipSlot(m - 88) : -1; }

static int fast_sw2m(int no)
{
  int m = no, next;
  if (no < 0 || no >= FAST_SWITCHES) return 127;
  if ((next = fast_flipEntry(no)) >= 0) return next;
  while ((next = fast_entryFlip(m)) >= 0) m = next;
  return m;
}

static int fast_m2sw(int col, int row)
{
  int n = col * 8 + row, next;
  if (n >= FAST_SWITCHES) return -1;
  if ((next = fast_entryFlip(n)) >= 0) return next;
  while ((next = fast_flipEntry(n)) >= 0) n = next;
  return n;
}

/* lamp n <-> matrix entry n - 1; the core passes and expects matrix columns counted from 1 */
static int fast_lamp2m(int no) { return no + 7; }
static int fast_m2lamp(int col, int row) { return (col - 1) * 8 + row + 1; }

/*-------------------------------------------------
/  the cabinet keys
/-------------------------------------------------*/
#define FAST_COMPORTS \
  PORT_START /* 2: CORE_COREINPORT */ \
    COREPORT_BITDEF(  0x0001, IPT_COIN1,        IP_KEY_DEFAULT) \
    COREPORT_BITDEF(  0x0002, IPT_START1,       IP_KEY_DEFAULT) \
    COREPORT_BIT(     0x0004, "Launch",         KEYCODE_ENTER) \
    COREPORT_BIT(     0x0010, "Tilt",           KEYCODE_INSERT) \
    COREPORT_BIT(     0x0020, "Back",           KEYCODE_7) \
    COREPORT_BIT(     0x0040, "Down",           KEYCODE_8) \
    COREPORT_BIT(     0x0080, "Up",             KEYCODE_9) \
    COREPORT_BIT(     0x0100, "Enter",          KEYCODE_0)

static SWITCH_UPDATE(fast)
{
  const fast_tSwitches *sw = &fast_game()->sw;
  int i;
  if (!inports) return;
  if (sw->coin >= 0) core_setSw(sw->coin, inports[CORE_COREINPORT] & 0x0001);
  if (sw->start >= 0) core_setSw(sw->start, inports[CORE_COREINPORT] & 0x0002);
  if (sw->launch >= 0) core_setSw(sw->launch, inports[CORE_COREINPORT] & 0x0004);
  if (sw->tilt >= 0) core_setSw(sw->tilt, inports[CORE_COREINPORT] & 0x0010);
  for (i = 0; i < 4; i++) if (sw->menu[i] >= 0) core_setSw(sw->menu[i], inports[CORE_COREINPORT] & (0x0020 << i));
}

/*-------------------------------------------------
/  the I/O
/-------------------------------------------------*/
/* A table sets switches from its own thread, and VPX runs a frame's physics in a burst: a fast ball
   through a trigger closes and opens it within a fraction of a millisecond, between two looks here.
   The core counts each change, so such a closure still reaches the board - active, then inactive */
static volatile UINT32 fast_swChanges[128];

static void fast_swChanged(int m)
{
  if (m >= 0 && m < 128) fast_swChanges[m]++;
}

static void fast_sync_switches(double now)
{
  int i;
  for (i = 0; i < FAST_SWITCHES; i++) {
    /* the count, then the level. core_setSw clears the bit, sets the level and only then counts, so
       a level that disagrees with the count's parity is a change half made: it waits for the next look */
    const UINT32 changes = fast_swChanges[fast_sw2m(i) & 127];
    const UINT8 active = core_getSw(i) ? 1 : 0;
    const int moved = active != locals.swState[i];
    if (moved != (int)((changes - locals.swSeen[i]) & 1) && !locals.swAgain[i]) {
      locals.swAgain[i] = 1;
      continue;
    }
    locals.swAgain[i] = 0;
    if (moved) {
      locals.swState[i] = active;
      fast_pinmame_set_switch(i, active, now);
    } else if (changes != locals.swSeen[i]) { /* changed and changed back since the last look */
      fast_pinmame_set_switch(i, !active, now);
      fast_pinmame_set_switch(i, active, now);
    }
    locals.swSeen[i] = changes;
  }
}

/* PinMAME runs a video frame of emulated time (16.7 ms) in one burst, then waits for real time to catch
   up; the game's commands arrive in the wait and are taken at the next burst, so a pulse shorter than a
   frame goes on and off within one burst, and a table, which reads the coils in real time, would almost
   never see it. So a pulse shows for FAST_COILSHOW_MS of emulated time at least (as Spooky's). The board,
   and so the game, keeps the real timing */
static int fast_output(int n, double now, int *on)   /* output n: is it on; has it fired since the last look */
{
  if (n < FAST_DRIVERS) {
    *on = fast_pinmame_driver_on(n, now);
    return fast_pinmame_driver_pulses(n) != 0;
  } else {
    const char kind = fast_game()->mechOut[n - FAST_DRIVERS].kind;
    const int id = fast_game()->mechOut[n - FAST_DRIVERS].id;
    if (kind == 'D' || kind == 'R') { /* a motor: no pulses, its running alone */
      *on = fast_pinmame_motor_run(id / 8, id % 8, now) == (kind == 'D' ? 1 : -1);
      return 0;
    }
    *on = kind ? fast_pinmame_mech_on(kind, id, now) : 0;
    return kind ? fast_pinmame_mech_fires(kind, id) != 0 : 0;
  }
}

static void fast_sync_coils(double now)
{
  const int (*flip)[2] = fast_game()->flipCoil;
  static const UINT32 flipBits[4] = { CORE_LLFLIPSOLBITS, CORE_LRFLIPSOLBITS, CORE_URFLIPSOLBITS, CORE_ULFLIPSOLBITS };
  const int outputs = 32 + core_gameData->hw.custSol;
  UINT32 sols = 0, sols2;
  int i, f;
  for (i = 0; i < outputs; i++) {
    const int sol = i < 32 ? i + 1 : FAST_FIRSTCUSTSOL + i - 32;
    int on;
    if (fast_output(i, now, &on) || (on && !locals.coilWasOn[i])) {
      locals.coilPulses[i]++;
      locals.coilShowUntil[i] = now + FAST_COILSHOW_MS;
    }
    locals.coilWasOn[i] = (UINT8)on;
    if (on) locals.coilLevel[i] = 255;
    else if (now >= locals.coilShowUntil[i]) locals.coilLevel[i] = 0;
    coreGlobals.physicOutputState[CORE_MODOUT_SOL0 + sol - 1].value = locals.coilLevel[i] / 255.0f;
    if (locals.coilLevel[i] && sol <= 32) sols |= CORE_SOLBIT(sol);
  }
  coreGlobals.solenoids = coreGlobals.pulsedSolState = sols;
  /* written once, below: a table reads it from its own thread at any time, and bits cleared here to be set again a
     moment later would show it a held flipper going off and on */
  sols2 = coreGlobals.solenoids2 & ~(UINT32)(CORE_LLFLIPSOLBITS | CORE_LRFLIPSOLBITS | CORE_URFLIPSOLBITS | CORE_ULFLIPSOLBITS);
  for (f = 0; f < 4; f++)
    if ((flip[f][0] >= 0 && locals.coilLevel[flip[f][0]]) || (flip[f][1] >= 0 && locals.coilLevel[flip[f][1]]))
      sols2 |= flipBits[f];
  coreGlobals.solenoids2 = sols2;
}

/* a switch the machine's own mechanism closes is the board's: PinMAME shows it as the board has it, and a table's sets of
   it are undone (as the Pinball Brothers boards' steppers') */
static void fast_sync_own_switches(void)
{
  int i, sw;
  for (i = 0; (sw = fast_pinmame_own_switch(i)) >= 0; i++) {
    int active;
    if (sw >= FAST_SWITCHES) continue;
    active = fast_pinmame_switch(sw);
    if ((core_getSw(sw) ? 1 : 0) != active) core_setSw(sw, active);
    locals.swState[sw] = (UINT8)active;
    locals.swSeen[sw] = fast_swChanges[fast_sw2m(sw) & 127];
    locals.swAgain[sw] = 0;
  }
}

static INTERRUPT_GEN(fast_io)
{
  if (locals.running) {
    const double now = fast_now();
    fast_sync_switches(now);
    fast_pinmame_pump(now);
    fast_sync_own_switches();
    fast_sync_coils(now);
  }
}

/* an LED's three channels as the lamps from *lamp on (red, green, blue) */
static void fast_lamp_rgb(UINT8 *matrix, int *lamp, unsigned rgb)
{
  int c;
  for (c = 0; c < 3; c++, (*lamp)++) {
    const unsigned v = (rgb >> (16 - 8 * c)) & 0xFF;
    coreGlobals.physicOutputState[CORE_MODOUT_LAMP0 + *lamp].value = v / 255.0f;
    if (v) matrix[*lamp / 8] |= 1 << (*lamp % 8);
  }
}

static void fast_fill_lamps(UINT8 *matrix)
{
  const int rgb = fast_pinmame_rgb_leds();   /* the legacy RGB bus's LEDs (Fathom), a LISY board's: such a machine has no others */
  const int *leds = fast_game()->leds;
  int board, i, lamp = 0;
  if (rgb > 0) {
    const double now = fast_now();
    for (i = 0; i < rgb && lamp + 3 <= coreGlobals.nLamps; i++) fast_lamp_rgb(matrix, &lamp, fast_pinmame_rgb_led(i, now));
    return;
  }
  for (board = 0; leds[board]; board++)
    for (i = 0; i < leds[board] && lamp + 3 <= coreGlobals.nLamps; i++) fast_lamp_rgb(matrix, &lamp, fast_pinmame_led(board, i));
}

static void fast_sync_lamps(void)
{
  UINT8 matrix[CORE_MAXLAMPCOL];
  int i;
  memset(matrix, 0, sizeof(matrix));
  fast_fill_lamps(matrix);
  /* each column written once: a table reads them from its own thread, and must not see lit lamps go off in between */
  for (i = 0; i < CORE_MAXLAMPCOL; i++) coreGlobals.lampMatrix[i] = matrix[i];
}

/*-------------------------------------------------
/  the SEG bus's displays: the game sends each its text (a character a digit, a point after one lights that
/  digit's point), which the board keeps; here as 7 segments and a comma. Fathom's displays are 7 segments
/  (the 1981 Bally layout), so letters are the 7-segment shapes of them, as near as there are
/-------------------------------------------------*/
static UINT16 fast_seg7(char c)
{
  /* ' ' to '_'; segments a-g are bits 0-6 */
  static const UINT8 shape[64] = {
    /*  !"#$%&' */ 0x00, 0x86, 0x22, 0x00, 0x6d, 0x00, 0x00, 0x20,
    /* ()*+,-./ */ 0x39, 0x0f, 0x00, 0x00, 0x00, 0x40, 0x00, 0x52,
    /* 01234567 */ 0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07,
    /* 89:;<=>? */ 0x7f, 0x6f, 0x00, 0x00, 0x00, 0x48, 0x00, 0x53,
    /* @ABCDEFG */ 0x5f, 0x77, 0x7c, 0x39, 0x5e, 0x79, 0x71, 0x3d,
    /* HIJKLMNO */ 0x76, 0x06, 0x1e, 0x76, 0x38, 0x37, 0x54, 0x3f,
    /* PQRSTUVW */ 0x73, 0x67, 0x50, 0x6d, 0x78, 0x3e, 0x3e, 0x3e,
    /* XYZ[\]^_ */ 0x76, 0x6e, 0x5b, 0x39, 0x64, 0x0f, 0x23, 0x08,
  };
  if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
  return c >= ' ' && c <= '_' ? shape[c - ' '] : 0;   /* '!' lights its point too */
}

static void fast_sync_segments(void)
{
  const int displays = fast_pinmame_seg_displays();
  int d, k;
  for (d = 0; d < displays && FAST_SEGDIGITS * (d + 1) <= CORE_SEGCOUNT; d++)
    for (k = 0; k < FAST_SEGDIGITS; k++) {
      fast_seg_digit digit;
      UINT16 w = 0;
      if (k < fast_pinmame_seg_digits(d) && fast_pinmame_seg(d, k, &digit))
        w = fast_seg7(digit.c) | (digit.dot || digit.comma ? 0x80 : 0);
      coreGlobals.segments[FAST_SEGDIGITS * d + k].w = w;
    }
}

static INTERRUPT_GEN(fast_vblank)
{
  char reason[128];
  int i;
  if (locals.running) {
    fast_sync_lamps();
    fast_sync_segments();
    for (i = 0; i < FAST_SERVOS; i++) locals.mech[i] = fast_pinmame_motor(1 + i / 8, i % 8);
    for (i = 0; i < FAST_MECHS - FAST_SERVOS && i < fast_pinmame_mech_steppers(); i++) {
      const double tenths = 10 * fast_pinmame_mech_position(i);
      locals.mech[FAST_SERVOS + i] = (int)(tenths < 0 ? tenths - 0.5 : tenths + 0.5);
    }
    /* the log: how the first minute goes, then once a minute */
    locals.frames++;
    if (locals.frames == 60 || locals.frames == 300 || locals.frames == 900 || locals.frames == 1800 || locals.frames % 3600 == 0) {
      char line[1024], counters[700], tally[600];
      int k, at = 0;
      fast_pinmame_counters(counters, sizeof(counters));
      snprintf(line, sizeof(line), "%u frames run: %s", locals.frames, counters);
      fast_log(line);
      tally[0] = 0;
      for (k = 0; k < FAST_OUTPUTS && at < (int)sizeof(tally) - 24; k++)
        if (locals.coilPulses[k]) {
          at += snprintf(tally + at, sizeof(tally) - at, "%s%s%dx%u", at ? " " : "", k < FAST_DRIVERS ? "" : "mech board's ",
            k < FAST_DRIVERS ? k : k - FAST_DRIVERS, (unsigned)locals.coilPulses[k]);
          locals.coilPulses[k] = 0;
        }
      snprintf(line, sizeof(line), "drivers on since the last line (driver x times): %s", at ? tally : "none");
      fast_log(line);
    }
    if (locals.frames % 60 == 1 && fast_pinmame_preparing(reason, sizeof(reason)) >= 0)
      usrintf_showmessage_secs(2, "FAST: %s", reason);
    if (!locals.warned && !fast_pinmame_running(reason, sizeof(reason))) {
      locals.warned = 1;
      usrintf_showmessage_secs(30, "FAST: %s", reason);
      fast_log(reason);
    }
  }
  core_updateSw(0); /* the flippers are the board's own (FLIP_SOL) */
}

/* what the vblank took of it this frame: the host (a VPX table's GetMech) asks from its own thread */
static int fast_getMech(int mechNo)
{
  return mechNo >= 0 && mechNo < FAST_MECHS ? locals.mech[mechNo] : 0;
}

/* the solenoids PinMAME numbers 51 on: drivers 32 on, then the mech board's outputs */
static int fast_getSol(int solNo)
{
  if (solNo < FAST_FIRSTCUSTSOL || solNo >= FAST_FIRSTCUSTSOL + core_gameData->hw.custSol) return 0;
  return locals.coilLevel[32 + solNo - FAST_FIRSTCUSTSOL]; /* as fast_sync_coils shows it */
}

/*-------------------------------------------------
/  PinMAME's screen: each of the game's screens a display of its own for a table, where its layout entry puts it
/  (CORE_VIDEO: top and left in pixels, start its height, length its width). The game draws them in one window;
/  the subsystem cuts each out of its newest picture (fast_pinmame_screen).
/  Black until the first; a picture not new leaves the screen as it is
/-------------------------------------------------*/
static void fast_screen(struct mame_bitmap *bitmap, int screen, const core_tLCDLayout *layout)
{
  const int top = layout->top, left = layout->left, width = layout->length, height = layout->start;
  const int fits = bitmap->width >= left + width && bitmap->height >= top + height;
  int r = -1;
  if (bitmap->depth == 32 && fits) {
    const int pitch = (int)(((UINT8 *)bitmap->line[1] - (UINT8 *)bitmap->line[0]) / 4);
    r = fast_pinmame_screen(screen, (unsigned int *)bitmap->line[top] + left, pitch, width, height);
  }
  if (r > 0) locals.shown[screen] = 1;
  else if (!locals.shown[screen] && fits) {
    struct rectangle own = { left, left + width - 1, top, top + height - 1 };
    fillbitmap(bitmap, 0, &own);
  }
}

static PINMAME_VIDEO_UPDATE(fast_video0) { (void)cliprect; fast_screen(bitmap, 0, layout); }
static PINMAME_VIDEO_UPDATE(fast_video1) { (void)cliprect; fast_screen(bitmap, 1, layout); }

static core_tLCDLayout fast_lcd[] = {
  {0, 0, FAST_HEIGHT0, FAST_WIDTH, CORE_VIDEO, (genf *)fast_video0, NULL},
  {FAST_HEIGHT0, 0, FAST_HEIGHT1, FAST_WIDTH, CORE_VIDEO, (genf *)fast_video1, NULL},
  {0}
};

/*-------------------------------------------------
/  the machine
/-------------------------------------------------*/
/* the set's zip on PinMAME's ROM path; *path: the ROM path's entry it is in */
static int fast_find_set(char *zip, int zip_size, int *path)
{
  char name[64];
  int i, n = osd_get_path_count(FILETYPE_ROM);
  zip[0] = 0;
  snprintf(name, sizeof(name), "%s.zip", Machine->gamedrv->name);
  for (i = 0; i < n && !zip[0]; i++)
    if (osd_get_path_info(FILETYPE_ROM, i, name) == PATH_IS_FILE) {
      if (osd_get_full_path(FILETYPE_ROM, i, name, zip, zip_size)) zip[0] = 0;
      else *path = i;
    }
  return zip[0] != 0;
}

/* the set holds the program the driver plays: its name, size and CRC in the zip's directory (the ROM builder
   checked the CRC when it made the set), the program itself not read */
static int fast_set_program(int path)
{
  const fast_tGameData *g = fast_game();
  struct zipent *ent;
  char name[64];
  int ok = 0;
  ZIP *zip;
  snprintf(name, sizeof(name), "%s.zip", Machine->gamedrv->name);
  if (!g->program.name) return 1;
  if ((zip = openzip(FILETYPE_ROM, path, name)) == NULL) return 0;
  while (!ok && (ent = readzip(zip)) != NULL)
    ok = strcmp(ent->name, g->program.name) == 0 && ent->uncompressed_size == g->program.size && ent->crc32 == g->program.crc;
  closezip(zip);
  return ok;
}

/* an MPF game's folder of the user's own: <set> on PinMAME's ROM path, the game's machine folder (used in place of the zip) */
static int fast_find_folder(char *folder, int folder_size)
{
  int i, n = osd_get_path_count(FILETYPE_ROM);
  folder[0] = 0;
  for (i = 0; i < n && !folder[0]; i++)
    if (osd_get_path_info(FILETYPE_ROM, i, Machine->gamedrv->name) == PATH_IS_DIRECTORY)
      if (osd_get_full_path(FILETYPE_ROM, i, Machine->gamedrv->name, folder, folder_size)) folder[0] = 0;
  return folder[0] != 0;
}

/* the machine folder is the version the driver plays: the file the row names, by its size and CRC */
static int fast_folder_program(const char *folder)
{
  const fast_tGameData *g = fast_game();
  char path[1100];
  UINT8 buf[4096];
  UINT32 crc = 0xFFFFFFFF, size = 0;
  size_t n, i;
  int bit;
  FILE *f;
  if (!g->program.name) return 1;
  snprintf(path, sizeof(path), "%s/%s", folder, g->program.name);
  if ((f = fopen(path, "rb")) == NULL) return 0;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
    size += (UINT32)n;
    for (i = 0; i < n; i++) {
      crc ^= buf[i];
      for (bit = 0; bit < 8; bit++) crc = (crc >> 1) ^ (0xEDB88320 & (0 - (crc & 1)));
    }
  }
  fclose(f);
  return size == g->program.size && ~crc == g->program.crc;
}

/* a program game's set: its zip, its folder, or both; the folder is named even when it is not there yet (the zip is
   unpacked there), as P-ROC's. PinMAME's loader has checked its programs (the ROMs) */
static int fast_find_program(char *folder, int folder_size, char *zip, int zip_size)
{
  int path = 0;
  fast_find_folder(folder, folder_size);
  fast_find_set(zip, zip_size, &path);
  if (!folder[0] && zip[0] && (int)strlen(zip) < folder_size) {
    strcpy(folder, zip);
    folder[strlen(folder) - 4] = 0;
  }
  return folder[0] != 0;
}

static MACHINE_INIT(fast)
{
  static char set[1024], state[1024], folder[1024];
  fast_start_info info;
  char error[256];
  int i, path = 0;

  memset(&locals, 0, sizeof(locals));
  for (i = 0; i < FAST_SERVOS; i++) locals.mech[i] = -1;
  fast_pinmame_set_log(fast_log);
  if (fast_game()->start) {
    if (!fast_find_program(folder, sizeof(folder), set, sizeof(set))) {
      usrintf_showmessage_secs(30, "FAST: the set %s is not on the ROM path (a folder or a zip)", Machine->gamedrv->name);
      fast_log("the set is not on the ROM path (a folder or a zip)");
      return;
    }
    fast_log(folder);
    if (set[0]) fast_log(set);
  } else if (fast_game()->mpf && fast_find_folder(set, sizeof(set))) {
    fast_log(set);
    fast_log("the set: a folder of the user's own, used as it is in place of the zip");
    if (!fast_folder_program(set)) {
      usrintf_showmessage_secs(30, "FAST: the folder %s holds another version of the game: build the set again", Machine->gamedrv->name);
      fast_log("the set's folder is not the version the driver plays");
      return;
    }
  } else {
    if (!fast_find_set(set, sizeof(set), &path)) {
      usrintf_showmessage_secs(30, "FAST: the set %s.zip is not on the ROM path", Machine->gamedrv->name);
      fast_log("the set's zip is not on the ROM path");
      return;
    }
    fast_log(set);
    if (!fast_set_program(path)) {
      usrintf_showmessage_secs(30, "FAST: %s.zip holds another version of the game's program: build the set again", Machine->gamedrv->name);
      fast_log("the set's program is not the one the driver plays");
      return;
    }
  }
  /* what the game writes: a folder of its own in PinMAME's NVRAM folder */
  if (osd_get_full_path(FILETYPE_NVRAM, 0, Machine->gamedrv->name, state, sizeof(state))) state[0] = 0;
  /* the core counts lamps in whole columns */
  coreGlobals.nLamps = 8 * (CORE_CUSTLAMPCOL + core_gameData->hw.lampCol);
  coreGlobals.nSolenoids = FAST_FIRSTCUSTSOL - 1 + core_gameData->hw.custSol;
  coreGlobals.nGI = 0;
  /* the board only reports levels, which the I/O writes as the outputs' values: no integrator */
  core_set_pwm_output_driver_value(CORE_MODOUT_LAMP0, coreGlobals.nLamps);
  core_set_pwm_output_driver_value(CORE_MODOUT_SOL0, coreGlobals.nSolenoids);
  /* what is active at rest - the trough's balls, the coin door closed - starts so in PinMAME's matrix too: a table sets it */
  if (fast_game()->rest) {
    const char *p = fast_game()->rest;
    while (*p) {
      const int n = atoi(p);
      if (n >= 0 && n < FAST_SWITCHES) core_setSw(n, 1);
      while (*p && *p != ' ') p++;
      while (*p == ' ') p++;
    }
  }
  for (i = 0; i < FAST_SWITCHES; i++) {
    locals.swState[i] = core_getSw(i) ? 1 : 0;
    locals.swSeen[i] = fast_swChanges[fast_sw2m(i) & 127];
  }
  core_swChangedHook = fast_swChanged;

  memset(&info, 0, sizeof(info));
  info.machine = fast_game()->machine;
  info.pack = set[0] ? set : NULL;
  info.set = fast_game()->start ? folder : NULL;
  info.start = fast_game()->start;
  info.windows = fast_game()->windows;
  info.state = state[0] ? state : NULL;
  info.godot = fast_game()->godot;
  info.mpf = fast_game()->mpf;
  info.bundle = fast_game()->bundle;
  info.first = fast_game()->first;
  info.width = fast_game()->width;
  info.height = fast_game()->height;
  info.screens = fast_game()->screens;
  for (i = 0; i < info.screens && i < 2; i++) info.screen[i] = fast_game()->screen[i];
  if (!fast_pinmame_start(&info, error, sizeof(error))) {
    usrintf_showmessage_secs(30, "FAST: %s", error);
    fast_log(error);
    core_swChangedHook = NULL;
    return;
  }
  /* the board's switches as PinMAME has them, before the game asks */
  for (i = 0; i < FAST_SWITCHES; i++) fast_pinmame_set_switch(i, locals.swState[i], fast_now());
  locals.running = 1;
  fast_log("the machine runs");
}

static MACHINE_STOP(fast)
{
  locals.running = 0;
  core_swChangedHook = NULL;
  fast_pinmame_stop();
}

/*-------------------------------------------------
/  sound: the game plays its own; the host brings it here (fast_pinmame_sound), so it is VPX's to place and to mix
/-------------------------------------------------*/
#define FAST_AUDIO_RATE 44100
static int fast_stream = -1;

static void fast_snd_update(int num, INT16 **buffer, int length)
{
  (void)num;
  if (length <= 0) return;
  if (!fast_pinmame_sound(buffer[0], buffer[1], length)) {
    memset(buffer[0], 0, (size_t)length * sizeof(INT16));
    memset(buffer[1], 0, (size_t)length * sizeof(INT16));
  }
}

static int fast_sh_start(const struct MachineSound *msound)
{
  const char *names[] = { "FAST Left", "FAST Right" };
  const int vol[2] = { MIXER(100, MIXER_PAN_LEFT), MIXER(100, MIXER_PAN_RIGHT) };
  (void)msound;
  fast_stream = stream_init_multi(2, names, vol, FAST_AUDIO_RATE, 0, fast_snd_update);
  return fast_stream < 0;
}

static void fast_sh_stop(void) { fast_stream = -1; }

static struct CustomSound_interface fast_sndInt = { fast_sh_start, fast_sh_stop, 0 };

/* the machine, but for its screen: each game's driver below gives PinMAME's screen the size its displays need */
MACHINE_DRIVER_START(fastcore)
  MDRV_IMPORT_FROM(PinMAME)
  MDRV_CORE_INIT_RESET_STOP(fast, NULL, fast)
  MDRV_CPU_ADD_TAG("mcpu", FAST, FAST_CPU_HZ)
  MDRV_CPU_MEMORY(fast_readmem, fast_writemem)
  MDRV_CPU_VBLANK_INT(fast_vblank, 1)
  MDRV_CPU_PERIODIC_INT(fast_io, FAST_IO_HZ)
  MDRV_SWITCH_UPDATE(fast)
  MDRV_SWITCH_CONV(fast_sw2m, fast_m2sw)
  MDRV_LAMP_CONV(fast_lamp2m, fast_m2lamp)
  MDRV_SOUND_ADD(CUSTOM, fast_sndInt)
  MDRV_SOUND_ATTRIBUTES(SOUND_SUPPORTS_STEREO)
MACHINE_DRIVER_END

/* Labyrinth's: its two screens, one below the other */
MACHINE_DRIVER_START(fast)
  MDRV_IMPORT_FROM(fastcore)
  MDRV_SCREEN_SIZE(FAST_WIDTH, FAST_HEIGHT0 + FAST_HEIGHT1)
  MDRV_VISIBLE_AREA(0, FAST_WIDTH - 1, 0, FAST_HEIGHT0 + FAST_HEIGHT1 - 1)
  MDRV_VIDEO_ATTRIBUTES(VIDEO_TYPE_RASTER | VIDEO_RGB_DIRECT | VIDEO_NEEDS_6BITS_PER_GUN)   /* 32-bit colour, as the game's */
MACHINE_DRIVER_END

/* Fathom's: its five segment displays, the apron's two screens below them side by side */
MACHINE_DRIVER_START(fastfathom)
  MDRV_IMPORT_FROM(fastcore)
  MDRV_SCREEN_SIZE(FAST_FATHOMW, FAST_FATHOMH)
  MDRV_VISIBLE_AREA(0, FAST_FATHOMW - 1, 0, FAST_FATHOMH - 1)
  MDRV_VIDEO_ATTRIBUTES(VIDEO_TYPE_RASTER | VIDEO_RGB_DIRECT | VIDEO_NEEDS_6BITS_PER_GUN)
MACHINE_DRIVER_END

/*-------------------------------------------------
/  the games
/-------------------------------------------------*/
#define FAST_INPUT_PORTS(name) \
  INPUT_PORTS_START(name) \
    CORE_PORTS \
    FAST_COMPORTS \
  INPUT_PORTS_END

/* lamps: the LEDs' three channels each, in whole columns past the 8 standard ones */
#define FAST_LAMPCOLS(lamps) (((lamps) + 7) / 8 - CORE_CUSTLAMPCOL)
#if (FAST_LAMPS6 + 7) / 8 > CORE_MAXLAMPCOL
#error "the FAST games' lamps need CORE_MAXLAMPCOL 288 or more (src/wpc/core.h)"
#endif
#if FAST_NCUSTSOLS + FAST_MECHOUTS > CORE_MODOUT_SOL_MAX - 50
#error "the FAST games' solenoids need CORE_MODOUT_SOL_MAX 80 or more (src/wpc/core.h)"
#endif
#define FAST_CORE_OF(disp, flips, swcols, lamps, custsols) \
  { GEN_FAST, disp, \
    { FLIP_SW(flips) | FLIP_SOL(flips), swcols, FAST_LAMPCOLS(lamps), custsols, 0, 0, 0, 0, fast_getSol, NULL, fast_getMech } }
#define FAST_CORE(disp) FAST_CORE_OF(disp, FLIP_L | FLIP_UR, 0, FAST_LAMPS, FAST_NCUSTSOLS)
/* Dune's and Winchester's: a 13th switch column, six LED boards, the mech board's outputs */
#define FAST_CORE_BOF(disp, flips) FAST_CORE_OF(disp, flips, 1, FAST_LAMPS6, FAST_NCUSTSOLS + FAST_MECHOUTS)
#define FAST_LEDS6 { 128, 128, 128, 128, 128, 128, 0 }

/*-------------------------------------------------------------------
/ Labyrinth (Barrels of Fun, 2025)
/ The game is a Godot 4.4.1 project on a FAST Neuron (firmware 02.25, which the game checks) with four
/ I/O boards in its loop (FP-I/O-0024, 0804, 3208, 1616: 80 switches, 36 drivers), the Neuron's own LEDs (56)
/ and a board of 128 playfield LEDs and six servos (b4); the topper's board (b5: 27 LEDs, on 0, 32, 64 and 96-119,
/ lamps 577 on; the game's servos 4 and 5, FROGGY and SNARF) answers too, as on a machine with the topper. The game's
/ own setting for it (TOPPER ENABLED) starts off, so a new player's settings start with it on. One 1280x1110 window: its
/ 1280x720 score screen on top (display 0), the playfield's 1280x390 screen below it (display 1).
/ Switches (the game's): coins 0-2 and 21 (the bill validator), the service buttons 4-7 (enter, exit, down, up),
/ 12 the coin door's interlock (active while closed), 13 tilt, 14 start, 20 launch, 19 a placebo button; the
/ flipper buttons 15 (lower left), 22 (lower right), 23 (upper right), their EOS 59, 60 and 43. The trough's
/ six optos 32-37, 38 its jam; the game has five balls: at rest on 32-36. The game inverts its 20 optos
/ (25-27, 32-38, 44, 45, 50, 55, 66, 67, 69, 72, 75, 77): a table sets them active with a ball there, as all.
/ Drivers (the game's, solenoid = driver + 1): 14 + 15 the lower left flipper (main, hold), 12 + 13 the lower
/ right one's, 25 + 26 the upper right one's; 17 the trough's eject, 16 the autoplunger; 18, 19 and 11 the
/ slingshots (right, left, upper right); 7 the knocker, 2 the shaker; 0 and 1 the GI and flash (levels).
/ The set: the program of Barrels of Fun's 2026.01.30 update as they ship it (labyrinth_260130.zip, from VPMU's ROM
/ builder): Godot 4.4.1's engine for Linux with the game's pack at its end
/-------------------------------------------------------------------*/
FAST_INPUT_PORTS(labyrinth)
static fast_tGameData labyrinthGameData = {
  FAST_CORE(fast_lcd), "labyrinth", "4.4.1", NULL, 1280, 1110, 2, { { 0, 0, 1280, 720 }, { 0, 720, 1280, 390 } },
  { { 15, 22, 59, 60, -1, 23, -1, 43 }, 0, 14, 20, 13, { 5, 6, 7, 4 } },
  { { 14, 15 }, { 12, 13 }, { 25, 26 }, { -1, -1 } },
  "12 32 33 34 35 36",
  { "GDCraze_linux_20260130.x86_64", 0xfe961108, 0x99ecb91c },  /* SHA-1 58e98b75805c3a3dbefd86369d18f6e7662ed752 */
  { 64, 128, 128, 0 }, { { 0, 0 } }, NULL, NULL, 0,
  "GDCraze/user_settings.cfg=[topper]\n\nenabled={\n\"current\": true\n}\n"   /* the game takes the rest from its own */
};
static void init_labyrinth(void) { core_gameData = &labyrinthGameData.core; }
ROM_START(labyrinth_260130)
  ROM_REGION(0x00001000, REGION_USER1, 0)
ROM_END
CORE_GAMEDEF(labyrinth, 260130, "Labyrinth (2026.01.30)", 2025, "Barrels of Fun", fast, 0)

/*-------------------------------------------------------------------
/ Dune (Barrels of Fun)
/ A Godot 4.5.2 project on a FAST Neuron with four I/O boards in its loop (FP-I/O-0024, 3208, 1616, 3208: 104 switches,
/ 40 drivers), its own LEDs and three boards of LEDs and servos (b4, 84, 86, two with a breakout board: 841, 861), and the
/ worm's controller, a board of its own on another port: two steppers, four magnets, two flashers, four switches. One
/ 1280x1110 window, as Labyrinth's: its 1280x720 score screen on top (display 0), the playfield's 1280x390 below it (display 1).
/ Switches (the game's): coins 0-2 and 21 (the bill validator), the service buttons 4-7 (enter, exit, down, up), 10 the
/ action button, 12 the coin door's interlock (active while closed), 13 tilt, 14 start, 19 a placebo, 20 a
/ launch button the game does not use: the plunger is the player's, the autoplunger for the balls the game launches itself
/ (and for the action button or a double flip, when the operator sets it so). The flipper
/ buttons 8 (lower left), 9 (upper left), 22 (lower right), their EOS 63, 66, 103. The trough's six optos 72-77, 78 its jam,
/ 79 the shooter lane; six balls: at rest on 72-77. 49-52 are the worm controller's: 49 and 50 the worm's opto ladder, 51 a
/ ball entering, 52 in its mouth.
/ Drivers (the game's, solenoid = driver + 1 to 32, driver + 19 from 32 on): 22 + 23 the lower left flipper (main, hold),
/ 28 + 29 the upper left one's, 36 + 37 the lower right one's; 39 the trough's eject, 38 the autoplunger; 19 and 35 the
/ slingshots; 16 the pop bumper; 7 the knocker, 2 the shaker.
/ The worm controller's: solenoid 73 the worm's mouth magnet, 74 the left orbit's, 75 the top orbit's, 76 the power field's;
/ 77 the left orbit's flasher, 78 the sand trap's. Its flasher 3 is none: the game fires it to hear the board answer.
/ Servos (mech 0, 1): the pain box, the harvester. Steppers (mech 16, 17, tenths): the worm's body 0 (down) to 870 (up), its
/ mouth 0 to 1250
/-------------------------------------------------------------------*/
FAST_INPUT_PORTS(dune)
static fast_tGameData duneGameData = {
  FAST_CORE_BOF(fast_lcd, FLIP_L | FLIP_UL), "dune", "4.5.2", NULL, 1280, 1110, 2, { { 0, 0, 1280, 720 }, { 0, 720, 1280, 390 } },
  { { 8, 22, 63, 103, 9, -1, 66, -1 }, 0, 14, 20, 13, { 5, 6, 7, 4 } },
  { { 22, 23 }, { 36, 37 }, { -1, -1 }, { 28, 29 } },
  "12 72 73 74 75 76 77",
  { "dune.pck", 1458339750u, 0xa0f22457 },
  FAST_LEDS6,
  { { 'M', 0 }, { 'M', 1 }, { 'M', 2 }, { 'M', 3 }, { 'F', 2 }, { 'F', 1 } }
};
static void init_dune(void) { core_gameData = &duneGameData.core; }
ROM_START(dune_261117)
  ROM_REGION(0x00001000, REGION_USER1, 0)
ROM_END
CORE_GAMEDEF(dune, 261117, "Dune (2026.11.17)", 2025, "Barrels of Fun", fast, 0)

/*-------------------------------------------------------------------
/ Winchester Mystery House (Barrels of Fun)
/ A Godot 4.5.2 project on a FAST Neuron with four I/O boards in its loop (FP-I/O-0024, 3208, 3208, 0804: 96 switches,
/ 28 drivers), its own LEDs and three boards of LEDs and servos (b4, 84, 86, two with a breakout board: 841, 861), and a
/ controller of its own on another port: the hall's turntable, six coils and magnets, a flasher, seven switches. One 3286x768
/ window: its 1366x768 score screen at the left (display 0), the playfield's 1920x720 one at the right (display 1), which the
/ game draws mirrored (left to right), for a player who sees it reflected: display 1 has it the right way round.
/ Switches (the game's): coins 0-2 and 23 (the bill validator), the service buttons 4-7 (enter, exit, down, up), 10 the
/ action button, 12 the coin door's interlock (active while closed), 13 tilt, 14 start, 19 a placebo, 20 a
/ launch button the game does not use: the plunger is the player's, the autoplunger for the balls the game launches itself
/ (and for the action button or a double flip, when the operator sets it so). The flipper
/ buttons 8 (lower left), 9 (upper left), 21 (lower right), 22 (upper right), their EOS 53, 84, 51, 42. The trough's six optos
/ 56-61, 62 its jam, 63 the shooter lane; six balls: at rest on 56-61. 96-102 are the controller's: 96 the turntable's home,
/ 97 and 100 the side ramp entered and made, 99 and 102 the right ramp entered, the left one made, 98 the stairs, 101 the web.
/ Drivers (the game's, solenoid = driver + 1): 14 + 15 the lower left flipper (main, hold), 11 + 12 the lower right one's,
/ 22 + 23 the upper left one's, 20 + 21 the upper right one's; 9 the trough's eject, 8 the autoplunger; 13 and 10 the
/ slingshots; 7 the knocker, 2 the shaker.
/ The controller's: solenoid 73 the left orbit's post, 74 the stairs' magnet, 75 the door's peg, 76 the seance table's post,
/ 77 the web's magnet, 78 the right ramp's diverter, 79 the flasher.
/ Servo (mech 0): the tower. Stepper (mech 16, tenths of a degree): the hall's turntable
/-------------------------------------------------------------------*/
#define FAST_WMHW0  1366      /* its score screen */
#define FAST_WMHH0  768
#define FAST_WMHW1  1920      /* the playfield's */
#define FAST_WMHH1  720       /* its window's last 48 rows there are empty */
static core_tLCDLayout winchester_disp[] = {
  { 0,           0, FAST_WMHH0, FAST_WMHW0, CORE_VIDEO, (genf *)fast_video0, NULL },
  { 0, FAST_WMHW0, FAST_WMHH1, FAST_WMHW1, CORE_VIDEO, (genf *)fast_video1, NULL },
  {0}
};
MACHINE_DRIVER_START(fastwinchester)
  MDRV_IMPORT_FROM(fastcore)
  MDRV_SCREEN_SIZE(FAST_WMHW0 + FAST_WMHW1, FAST_WMHH0)
  MDRV_VISIBLE_AREA(0, FAST_WMHW0 + FAST_WMHW1 - 1, 0, FAST_WMHH0 - 1)
  MDRV_VIDEO_ATTRIBUTES(VIDEO_TYPE_RASTER | VIDEO_RGB_DIRECT | VIDEO_NEEDS_6BITS_PER_GUN)
MACHINE_DRIVER_END

FAST_INPUT_PORTS(winchester)
static fast_tGameData winchesterGameData = {
  FAST_CORE_BOF(winchester_disp, FLIP_L | FLIP_U), "winchester", "4.5.2", NULL, FAST_WMHW0 + FAST_WMHW1, FAST_WMHH0, 2,
  { { 0, 0, FAST_WMHW0, FAST_WMHH0 }, { FAST_WMHW0, 0, FAST_WMHW1, FAST_WMHH1, 1 } },
  { { 8, 21, 53, 51, 9, 22, 84, 42 }, 0, 14, 20, 13, { 5, 6, 7, 4 } },
  { { 14, 15 }, { 11, 12 }, { 20, 21 }, { 22, 23 } },
  "12 56 57 58 59 60 61",
  { "winchester.pck", 1545451276u, 0x6ad9fa62 },
  FAST_LEDS6,
  { { 'C', 0 }, { 'C', 1 }, { 'C', 2 }, { 'C', 3 }, { 'C', 4 }, { 'C', 5 }, { 'F', 0 } }
};
static void init_winchester(void) { core_gameData = &winchesterGameData.core; }
ROM_START(winchester_261112)
  ROM_REGION(0x00001000, REGION_USER1, 0)
ROM_END
CORE_GAMEDEF(winchester, 261112, "Winchester Mystery House (2026.11.12)", 2025, "Barrels of Fun", fastwinchester, 0)

/*-------------------------------------------------------------------
/ Fathom Revisited (Haggis Pinball)
/ The game is MPF 0.57.1 + MPF-MC 0.57.0 on a FAST Neuron (firmware 02.06) with four I/O boards in its loop
/ (FP-I/O-1604, 0804, 1616, 3208: 72 switches, 32 drivers), the legacy RGB board FP-EXP-0800 (256 LEDs: lamps 1-768)
/ and the SEG board FP-DSP-0007: five displays in the backbox, the 1981 Bally layout (players 1-4, 7 digits each:
/ digits 0, 7, 14, 21; then 6 digits for the ball and credits: 28): displays 0-4. Its two 1280x480 screens on the
/ apron (MPF-MC's displays lcd_left and lcd_right, side by side in its 2560x480 window): displays 5 and 6.
/ Switches (the game's; 1604 0-15, 0804 16-23, 1616 24-39, 3208 40-71): coins 0-2 (left, right, middle), 3 start, the
/ service buttons 4-7 (escape, down, up, enter), the flipper buttons 8 (left), 9 (right) and 10 (the right button's
/ second switch, for the upper right flipper), 11 the tilt bob, 12 the coin door. The trough's four optos 57-60, 56 its
/ jam; 64 the shooter lane. The game's NC switches (its drop targets, saucers, trough optos and jam, the left leaf): a
/ table sets them as the game names them (a target down, a ball there), as all. At rest: the trough's four balls.
/ Drivers (solenoid = driver + 1): 27 the left flipper, 26 the right, 20 the upper right (one coil each, held at 1/8);
/ 25 the trough's eject, 24 the shooter lane's plunger; 29 and 28 the slingshots (left, right); 8-10 the pop bumpers;
/ 0 the underwater lighting (a level).
/ The set: the game's machine folder as the cabinet's disk image of 2024.05.29 holds it (/game/code; its game code
/ version 88), fathomr_240529.zip on the ROM path. 2024 is that code's year
/-------------------------------------------------------------------*/
static core_tLCDLayout fathom_disp[] = {
  { 0,  0,  0, 7, CORE_SEG8 }, { 0, 18,  7, 7, CORE_SEG8 },
  { 8,  0, 14, 7, CORE_SEG8 }, { 8, 18, 21, 7, CORE_SEG8 },
  { 4, 10, 28, 6, CORE_SEG8 },
  { FAST_LCDTOP,         0, FAST_LCDH, FAST_LCDW, CORE_VIDEO, (genf *)fast_video0, NULL },
  { FAST_LCDTOP, FAST_LCDW, FAST_LCDH, FAST_LCDW, CORE_VIDEO, (genf *)fast_video1, NULL },
  {0}
};
FAST_INPUT_PORTS(fathomr)
static fast_tGameData fathomGameData = {
  FAST_CORE(fathom_disp), "fathom", NULL, "0.57.1", 2560, 480, 2, { { 0, 0, 1280, 480 }, { 1280, 0, 1280, 480 } },
  { { 8, 9, -1, -1, -1, 10, -1, -1 }, 0, 3, -1, 11, { 4, 5, 6, 7 } },
  { { 27, -1 }, { 26, -1 }, { 20, -1 }, { -1, -1 } },
  "57 58 59 60",
  { "config/variables.yaml", 26163, 0x8eef70ff }   /* SHA-1 fbc4974b9ab68fbbba70179118f82fc89cc947c5 */
};
static void init_fathomr(void) { core_gameData = &fathomGameData.core; }
ROM_START(fathomr_240529)
  ROM_REGION(0x00001000, REGION_USER1, 0)
ROM_END
CORE_GAMEDEF(fathomr, 240529, "Fathom Revisited (2024.05.29)", 2024, "Haggis Pinball", fastfathom, 0)

/*-------------------------------------------------------------------
/ HEXA Pinball's games: their maker's own MPF 0.55.1 and MPF-MC 0.55.0 (Python 3.8), no FAST board: one I/O board that
/ speaks LISY (src/fast/lisy_board.h: 96 switches, 48 solenoids, the LEDs), whose flippers, slingshots and bumpers the
/ board works by the rules the game gives it. The config comes as MPF's production bundles, which our launcher puts our
/ settings over (mpf/vpmu_mpf_bundle.py). One 1280x720 screen (display 0). The lamps are the board's channels + 1: a LED
/ whose first channel is c is lamps c+1, c+2, c+3, red, green, blue however it is wired. The set: the update as its
/ maker ships it (the game's files, its compiled code out of __pycache__, the maker's changed MPF files where the
/ update has them); the bundle tells its version
/-------------------------------------------------------------------*/
static core_tLCDLayout lisy_disp[] = {
  {0, 0, FAST_HEIGHT0, FAST_WIDTH, CORE_VIDEO, (genf *)fast_video0, NULL},
  {0}
};
MACHINE_DRIVER_START(fastlisy)
  MDRV_IMPORT_FROM(fastcore)
  MDRV_SCREEN_SIZE(FAST_WIDTH, FAST_HEIGHT0)
  MDRV_VISIBLE_AREA(0, FAST_WIDTH - 1, 0, FAST_HEIGHT0 - 1)
  MDRV_VIDEO_ATTRIBUTES(VIDEO_TYPE_RASTER | VIDEO_RGB_DIRECT | VIDEO_NEEDS_6BITS_PER_GUN)
MACHINE_DRIVER_END

/*-------------------------------------------------------------------
/ The 3 Musketeers
/ Switches (the game's): coins 80-83, the service buttons 84-87 (up, enter, down, escape), the flipper buttons 89 (left)
/ and 88 (right), their EOS 29 and 30, 90 launch, 91 the action button, 93 tilt, 94 the coin door, 95 start. The trough's six
/ balls 1, 5, 6, 13, 7, 8, 2 its jam; 14 the shooter lane; 18-20 the gun's places (18 at rest), 63, 56, 57 the swing's (top,
/ centre, bottom); 21 the VUK, 59-61 the lock, 39, 32, 33 the drop targets, 44 the bash toy; the slingshots 58 and 11.
/ Solenoids (the game's coil + 1 to 32, + 19 from 32 on): coils 4 + 38 the left flipper (main, hold), 3 + 37 the right one's;
/ 0 and 1 the slingshots (left, right), 5 the trough's eject, 6 the plunger, 7 the lock, 9 the bash toy up, 10 and 12 the orbits'
/ diverters (left, right), 11 the VUK, 14 the drop targets' reset, 22 and 23 the start and launch buttons' lamps, 24 and 25 the
/ gun's motor (its two ways), 26 and 27 the swing's, 32 the gun's diverter, 33 the backboard's, 36 the gun, 39 the knocker,
/ 40 the shaker. LEDs: 433, channels 0-509 and 600-1388
/-------------------------------------------------------------------*/
#define FAST_T3MLAMPS 1389
FAST_INPUT_PORTS(t3m)
static fast_tGameData t3mGameData = {
  FAST_CORE_OF(lisy_disp, FLIP_L, 0, FAST_T3MLAMPS, FAST_NCUSTSOLS), "t3m", NULL, "0.55.1", FAST_WIDTH, FAST_HEIGHT0, 1,
  { { 0, 0, FAST_WIDTH, FAST_HEIGHT0 } },
  { { 89, 88, 29, 30, -1, -1, -1, -1 }, 80, 95, 90, 93, { 87, 86, 84, 85 } },
  { { 4, 38 }, { 3, 37 }, { -1, -1 }, { -1, -1 } },
  "1 5 6 7 8 13 18",
  { "mpf_config.bundle", 7118848, 0xcbef9fa0 },
  { 0 }, { { 0, 0 } }, NULL, NULL, 1
};
static void init_t3m(void) { core_gameData = &t3mGameData.core; }
ROM_START(t3m_1002)
  ROM_REGION(0x00001000, REGION_USER1, 0)
ROM_END
CORE_GAMEDEF(t3m, 1002, "The 3 Musketeers (1.002)", 2026, "HEXA Pinball", fastlisy, 0)

/*-------------------------------------------------------------------
/ Space Hunt
/ Switches (the game's): coins 80-82, the service buttons 84-87 (up, enter, down, escape), the flipper buttons 89 (left),
/ 88 (right) and 90 (the upper right one's), their EOS 29, 30 and 31, 94 launch, 93 tilt, 51 the coin door (active while
/ open), 95 start. The trough's four balls 1, 5, 6, 13, 2 its jam; 14 the shooter lane; the scoops 0 (left) and 50 (lock); the drop
/ targets 28 (shooter), 21 (lock), 40 (mini playfield); the bumpers 24 and 17, the slingshots 57 and 11.
/ Solenoids (the game's coil + 1 to 32, + 19 from 32 on): coils 4 + 38 the left flipper (main, hold), 3 + 37 the right one's,
/ 2 + 36 the upper right one's; 0 and 1 the slingshots, 10 and 11 the bumpers (right, left), 5 the trough's eject, 6 the
/ plunger, 7-9 the drop targets' resets and 32-34 the coils that drop them (shooter, lock, mini playfield), 12 and 14 the
/ scoops (lock, left), 39 the knocker, 22 the start button's lamp, 24-31 flashers. LEDs: 127, channels 0-221 and 240-398
/-------------------------------------------------------------------*/
#define FAST_SPACEHUNTLAMPS 399
FAST_INPUT_PORTS(spacehunt)
static fast_tGameData spacehuntGameData = {
  FAST_CORE_OF(lisy_disp, FLIP_L | FLIP_UR, 0, FAST_SPACEHUNTLAMPS, FAST_NCUSTSOLS), "spacehunt", NULL, "0.55.1", FAST_WIDTH, FAST_HEIGHT0, 1,
  { { 0, 0, FAST_WIDTH, FAST_HEIGHT0 } },
  { { 89, 88, 29, 30, -1, 90, -1, 31 }, 80, 95, 94, 93, { 87, 86, 84, 85 } },
  { { 4, 38 }, { 3, 37 }, { 2, 36 }, { -1, -1 } },
  "1 5 6 13",
  { "mpf_config.bundle", 3723176, 0x62262fd7 },
  { 0 }, { { 0, 0 } }, NULL, NULL, 1
};
static void init_spacehunt(void) { core_gameData = &spacehuntGameData.core; }
ROM_START(spacehunt_0998)
  ROM_REGION(0x00001000, REGION_USER1, 0)
ROM_END
CORE_GAMEDEF(spacehunt, 0998, "Space Hunt (0.998)", 2026, "HEXA Pinball", fastlisy, 0)

#if HAS_PROC
/*-------------------------------------------------------------------
/ Predator (Pinball Brothers)
/ Two Linux programs in /opt/game, for the maker's Yocto system: pinprog, the rules, the sound and the boards, and vidprog,
/ which draws its one 1920x1080 screen (display 0) and takes its commands from pinprog over 127.0.0.1. A FAST Neuron with
/ four I/O boards in its loop (FP-I/O-0024, 3208, 1616, 3208: 104 switches, 40 drivers), its own LEDs, two boards of LEDs and
/ motors (b4, d0) and the shaker's (30). The names are the game's own (its switch, driver and motor tables).
/ Switches: the service buttons 0-3 (escape, down, up, enter), 4 the coin door's interlock (active while closed), the coins
/ 5-7 (COIN 2-4), 10 start, 11 tilt, 14 the lock down bar, 18 launch; the flipper buttons 8 (left), 16 (right), 17 (upper
/ right: its second stage) and 9 (upper left: no flipper), their EOS 36, 54, 67. The trough's six optos 24-29, 30 its jam, 31
/ the shooter lane; six balls: at rest on 24-29. Optos (a table sets them active with a ball there, as all): 24-30, 41,
/ 42, 48, 49, 52, 53, 65, 66, 73, 80, 81, 83-91, 96-98.
/ Drivers (solenoid = driver + 1 to 32, driver + 19 from 32 on): 9 + 11 the left flipper (power, hold), 8 + 10 the right one's,
/ 20 + 21 the upper right one's; 17 the trough's release, 16 the auto launch; 13 and 12 the slingshots (left, right), 31 and
/ 30 the pop bumpers; 7 the knocker; 22 the scoop, 14 the minigun's kicker, 19 its loader; 23, 24, 28 the drop targets' resets
/ (left bank, single, top bank); the up posts 15 (inlane), 18 (minigun), 25 (under the ramp), 27 (left orbit), 29
/ (helicopter); 26 the ramp's diverter; 38 and 39 the magnets (lock, orbit); 0-6 the cabinet's lamps and grounds (2 start,
/ 4 launch, 5 the backbox).
/ The Predator figure has a controller of its own, which the board model has (fast_board.h's positioner): drivers 32-36 send
/ it up, down, right, to the centre and left, 37 stops it or slows its next move; its switches 80 and 83-87 are the board's.
/ Motors: the helicopter's servo is mech 0 (0-255); solenoid 73 is the minigun's motor forward, 74 back, 75 the shaker.
/ Lamps: 128 LEDs each of 48 (from lamp 1), b4 (385) and d0 (769); d0's LEDs 64-87 are the apron's Yautja numerals.
/ The set: the root of the machine as the maker's updates make it (1.0's files with 1.0.2's over them) as game/root, with
/ the system libraries the two programs load
/-------------------------------------------------------------------*/
#define FAST_HDW 1920
#define FAST_HDH 1080
static core_tLCDLayout predator_disp[] = {
  {0, 0, FAST_HDH, FAST_HDW, CORE_VIDEO, (genf *)fast_video0, NULL},
  {0}
};
MACHINE_DRIVER_START(fastpredator)
  MDRV_IMPORT_FROM(fastcore)
  MDRV_SCREEN_SIZE(FAST_HDW, FAST_HDH)
  MDRV_VISIBLE_AREA(0, FAST_HDW - 1, 0, FAST_HDH - 1)
  MDRV_VIDEO_ATTRIBUTES(VIDEO_TYPE_RASTER | VIDEO_RGB_DIRECT | VIDEO_NEEDS_6BITS_PER_GUN)
MACHINE_DRIVER_END

FAST_INPUT_PORTS(predator)
static fast_tGameData predatorGameData = {
  { GEN_FAST, predator_disp,
    { FLIP_SW(FLIP_L | FLIP_U) | FLIP_SOL(FLIP_L | FLIP_UR), 1, FAST_LAMPCOLS(3 * 3 * 128), FAST_NCUSTSOLS + FAST_MECHOUTS, 0, 0, 0, 0,
      fast_getSol, NULL, fast_getMech } },
  "predator", NULL, NULL, FAST_HDW, FAST_HDH, 1, { { 0, 0, FAST_HDW, FAST_HDH } },
  { { 8, 16, 36, 54, 9, 17, -1, 67 }, 5, 10, 18, 11, { 0, 1, 2, 3 } },
  { { 9, 11 }, { 8, 10 }, { 20, 21 }, { -1, -1 } },
  "4 24 25 26 27 28 29",
  { NULL, 0, 0 },
  { 128, 128, 128, 0 },
  { { 'D', 2 * 8 + 1 }, { 'R', 2 * 8 + 1 }, { 'D', 3 * 8 + 0 } },
  "SDL_AUDIODRIVER=dsp VPMU_ELF_READ_AHEAD=/opt/game/audio /opt/game/pinprog ; VPMU_ELF_SCREENS=1920x1080 GST_REGISTRY_FORK=no GST_PLUGIN_PATH=/lib/gstreamer-1.0 "
    "/opt/game/vidprog",
  "1920x1080"
};
static void init_predator(void) { core_gameData = &predatorGameData.core; }
ROM_START(predator_102)
  ROM_REGION(0x00500000, REGION_USER1, 0)
    ROM_LOAD("game/root/opt/game/pinprog", 0x00000000, 3963688, CRC(2e9f6517) SHA1(5aebd9f61988a37936be3302fd29036c1fabe623))
    ROM_LOAD("game/root/opt/game/vidprog", 0x00400000, 827784, CRC(33a7ba46) SHA1(aaf4e21d3b5828f1f63ae9074dc7fb42e914b7d5))
ROM_END
CORE_GAMEDEF(predator, 102, "Predator (1.0.2)", 2026, "Pinball Brothers", fastpredator, 0)
#endif /* HAS_PROC */

#endif /* HAS_FAST */
