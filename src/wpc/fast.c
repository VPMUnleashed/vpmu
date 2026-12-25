// license:BSD-3-Clause

/************************************************************************************************
  The PC games on FAST Pinball's boards: Barrels of Fun's (Labyrinth first)

  The game is a Godot program for Linux on a PC in the cabinet; it drives the playfield through a FAST
  Neuron controller (its NET bus: the I/O loop, switches and drivers; its EXP bus: LEDs and servos) and draws
  its own screens and plays its own sound. src/fast runs it as its maker ships it: its Godot pack on the
  official Godot of the game's version for Windows, which VPMU's ROM builder puts once beside this library
  (godot/<version>/), with our extension (vpmu_fast_gd.dll, beside this library) for the one class of its
  engine's own, SerialPort, whose ports are the board's links. The board is src/fast's model of the Neuron and
  its boards (fast_board.h), which this driver connects to PinMAME. The game draws all its screens in one
  window, which the extension keeps out of sight and takes each picture of: PinMAME's screen shows them, each
  of the game's screens a display of its own (fast_video). The game keeps its settings, audits and high
  scores in its user data, below PinMAME's nvram/<set>/.

  A set is <set>.zip on PinMAME's ROM path: the game's program from its update as its maker ships it, stored,
  which the ROM builder ends with a pack trailer so that Godot opens the zip itself as the game's pack. Nothing is
  unpacked. The program (the game's engine for Linux, its pack at its end) is too large to load as a ROM, so the
  driver checks it by its entry in the zip's directory: its name, size and CRC. (The update's other files, the
  cabinet's updater, are in no set: one holds the update's passphrase.)

  PinMAME numbers are the game's own (FAST's: its switch, driver and servo numbers):
    switches 0-95     the I/O loop's switches, as the game sees them: active is a ball on it, a button in, an
                      opto's beam broken (the board keeps the line the way round the game sets it, so a
                      table sets them as the game names them). The title's flipper buttons and EOS switches
                      sit in PinMAME's flipper column, so the flipper keys reach them
    solenoids 1-32    drivers 0-31, as driver + 1
    solenoids 51-72   drivers 32-53
    lamps 1-960       the RGB LEDs' channels, by board: LED k on the Neuron's own (EXP 48, k 0-63) is lamps
                      3k+1, 3k+2, 3k+3 (red, green, blue); LED k on the second board (b4, k 0-127) is lamps
                      193+3k, 194+3k, 195+3k; LED k on the topper's (b5, k 0-127) is lamps 577+3k, 578+3k,
                      579+3k. Up to 1024 lamps (CORE_MAXLAMPCOL 128)
    mech 0-7          the second board's servos (b4), 8-15 the topper's: their position, 0-255; -1 before
                      the game set one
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
#define FAST_SWITCHES     96
#define FAST_DRIVERS      54        /* 0-31 solenoids 1-32, 32-53 the custom ones 51-72 */
#define FAST_FIRSTCUSTSOL CORE_FIRSTCUSTSOL
#define FAST_NCUSTSOLS    (FAST_DRIVERS - 32)
#define FAST_COILSHOW_MS  40.0      /* the least time a pulse shows to a table (fast_sync_coils) */
#define FAST_LEDS0        64        /* the Neuron's own LEDs that are lamps */
#define FAST_LEDS1        128       /* the second board's */
#define FAST_LEDS2        128       /* the topper's */
#define FAST_LAMPS        (3 * (FAST_LEDS0 + FAST_LEDS1 + FAST_LEDS2))
#define FAST_MECHS        16
#define FAST_WIDTH        1280      /* PinMAME's screen: the game's screens, one below the other */
#define FAST_HEIGHT0      720       /* Labyrinth: the score screen (ScoreView's) */
#define FAST_HEIGHT1      390       /* and the playfield's (the table's) */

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
  int width, height;     /* the game's window */
  int screens;
  fast_rect screen[2];   /* its screens: rectangles of its window, shown one below the other */
  fast_tSwitches sw;
  int flipCoil[3][2];    /* the lower left, lower right and upper right flippers' drivers: main, hold (-1: none) */
  const char *rest;      /* switches the machine starts active, space-separated: those active at rest (a table may change them) */
  struct { const char *name; UINT32 size, crc; } program;   /* the game's program in the set, its pack at its end */
} fast_tGameData;

static const fast_tGameData *fast_game(void) { return (const fast_tGameData *)core_gameData; }

static struct {
  int running, warned;
  UINT8 swState[FAST_SWITCHES];
  UINT32 swSeen[FAST_SWITCHES];
  UINT8 swAgain[FAST_SWITCHES];
  int mech[FAST_MECHS];
  UINT32 coilPulses[FAST_DRIVERS];
  UINT8 coilWasOn[FAST_DRIVERS];
  UINT8 coilLevel[FAST_DRIVERS];     /* the level PinMAME shows: the board's, a pulse held on */
  double coilShowUntil[FAST_DRIVERS];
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
/  switch numbers <-> PinMAME's matrix (12 columns of 8)
/    0-95 matrix entries 0-95, except that the title's flipper switches and the numbers 88-95
/         trade places: the flipper switches go to column 11, PinMAME's flipper column
/-------------------------------------------------*/
static int fast_flipSlot(int k)
{
  static const int slot[8] = { 3, 1, 2, 0, 7, 5, 6, 4 }; /* entry 88 + k holds flip[slot[k]] */
  return fast_game()->sw.flip[slot[k]];
}

static int fast_swap(int n)
{
  int k;
  for (k = 0; k < 8; k++) {
    const int flip = fast_flipSlot(k);
    if (flip < 0) continue;
    if (n == flip) return 88 + k;
    if (n == 88 + k) return flip;
  }
  return n;
}

static int fast_sw2m(int no) { return no >= 0 && no < FAST_SWITCHES ? fast_swap(no) : 127; }
static int fast_m2sw(int col, int row) { const int m = col * 8 + row; return m < FAST_SWITCHES ? fast_swap(m) : -1; }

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
static void fast_sync_coils(double now)
{
  const int (*flip)[2] = fast_game()->flipCoil;
  static const UINT32 flipBits[3] = { CORE_LLFLIPSOLBITS, CORE_LRFLIPSOLBITS, CORE_URFLIPSOLBITS };
  UINT32 sols = 0;
  int i, f;
  for (i = 0; i < FAST_DRIVERS; i++) {
    const int sol = i < 32 ? i + 1 : FAST_FIRSTCUSTSOL + i - 32;
    const int on = fast_pinmame_driver_on(i, now);
    if (fast_pinmame_driver_pulses(i) || (on && !locals.coilWasOn[i])) {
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
  coreGlobals.solenoids2 &= ~(UINT32)(CORE_LLFLIPSOLBITS | CORE_LRFLIPSOLBITS | CORE_URFLIPSOLBITS);
  for (f = 0; f < 3; f++)
    if ((flip[f][0] >= 0 && locals.coilLevel[flip[f][0]]) || (flip[f][1] >= 0 && locals.coilLevel[flip[f][1]]))
      coreGlobals.solenoids2 |= flipBits[f];
}

static INTERRUPT_GEN(fast_io)
{
  if (locals.running) {
    const double now = fast_now();
    fast_sync_switches(now);
    fast_pinmame_pump(now);
    fast_sync_coils(now);
  }
}

static void fast_sync_lamps(void)
{
  int board, i, c, lamp = 0;
  memset((void *)coreGlobals.lampMatrix, 0, sizeof(coreGlobals.lampMatrix));
  for (board = 0; board < 3; board++) {
    const int n = board == 0 ? FAST_LEDS0 : board == 1 ? FAST_LEDS1 : FAST_LEDS2;   /* a board not there: all off */
    for (i = 0; i < n; i++) {
      const unsigned rgb = fast_pinmame_led(board, i);
      for (c = 0; c < 3; c++, lamp++) {
        const unsigned v = (rgb >> (16 - 8 * c)) & 0xFF;
        coreGlobals.physicOutputState[CORE_MODOUT_LAMP0 + lamp].value = v / 255.0f;
        if (v) coreGlobals.lampMatrix[lamp / 8] |= 1 << (lamp % 8);
      }
    }
  }
}

static INTERRUPT_GEN(fast_vblank)
{
  char reason[128];
  int i;
  if (locals.running) {
    fast_sync_lamps();
    for (i = 0; i < FAST_MECHS; i++) locals.mech[i] = fast_pinmame_motor(1 + i / 8, i % 8);
    /* the log: how the first minute goes, then once a minute */
    locals.frames++;
    if (locals.frames == 60 || locals.frames == 300 || locals.frames == 900 || locals.frames == 1800 || locals.frames % 3600 == 0) {
      char line[1024], counters[700], tally[600];
      int k, at = 0;
      fast_pinmame_counters(counters, sizeof(counters));
      snprintf(line, sizeof(line), "%u frames run: %s", locals.frames, counters);
      fast_log(line);
      tally[0] = 0;
      for (k = 0; k < FAST_DRIVERS && at < (int)sizeof(tally) - 16; k++)
        if (locals.coilPulses[k]) {
          at += snprintf(tally + at, sizeof(tally) - at, "%s%dx%u", at ? " " : "", k, (unsigned)locals.coilPulses[k]);
          locals.coilPulses[k] = 0;
        }
      snprintf(line, sizeof(line), "drivers on since the last line (driver x times): %s", at ? tally : "none");
      fast_log(line);
    }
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

/* the solenoids PinMAME numbers 51 on: drivers 32 on */
static int fast_getSol(int solNo)
{
  if (solNo < FAST_FIRSTCUSTSOL || solNo >= FAST_FIRSTCUSTSOL + FAST_NCUSTSOLS) return 0;
  return locals.coilLevel[32 + solNo - FAST_FIRSTCUSTSOL]; /* as fast_sync_coils shows it */
}

/*-------------------------------------------------
/  PinMAME's screen: the game's screens, one below the other, each a display of its own for a table. The
/  game draws them in one window; the subsystem cuts each out of its newest picture (fast_pinmame_screen).
/  Black until the first; a picture not new leaves the screen as it is
/-------------------------------------------------*/
static void fast_screen(struct mame_bitmap *bitmap, int screen, int top, int height)
{
  int r = -1;
  if (bitmap->depth == 32 && bitmap->width >= FAST_WIDTH && bitmap->height >= top + height) {
    const int pitch = (int)(((UINT8 *)bitmap->line[1] - (UINT8 *)bitmap->line[0]) / 4);
    r = fast_pinmame_screen(screen, (unsigned int *)bitmap->line[top], pitch, FAST_WIDTH, height);
  }
  if (r > 0) locals.shown[screen] = 1;
  else if (!locals.shown[screen] && bitmap->height >= top + height) {
    struct rectangle own = { 0, FAST_WIDTH - 1, top, top + height - 1 };
    fillbitmap(bitmap, 0, &own);
  }
}

static PINMAME_VIDEO_UPDATE(fast_video0) { (void)layout; (void)cliprect; fast_screen(bitmap, 0, 0, FAST_HEIGHT0); }
static PINMAME_VIDEO_UPDATE(fast_video1) { (void)layout; (void)cliprect; fast_screen(bitmap, 1, FAST_HEIGHT0, FAST_HEIGHT1); }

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

static MACHINE_INIT(fast)
{
  static char zip[1024], state[1024];
  fast_start_info info;
  char error[256];
  int i, path = 0;

  memset(&locals, 0, sizeof(locals));
  for (i = 0; i < FAST_MECHS; i++) locals.mech[i] = -1;
  fast_pinmame_set_log(fast_log);
  if (!fast_find_set(zip, sizeof(zip), &path)) {
    usrintf_showmessage_secs(30, "FAST: the set %s.zip is not on the ROM path", Machine->gamedrv->name);
    fast_log("the set's zip is not on the ROM path");
    return;
  }
  fast_log(zip);
  if (!fast_set_program(path)) {
    usrintf_showmessage_secs(30, "FAST: %s.zip holds another version of the game's program: build the set again", Machine->gamedrv->name);
    fast_log("the set's program is not the one the driver plays");
    return;
  }
  /* what the game writes: a folder of its own in PinMAME's NVRAM folder */
  if (osd_get_full_path(FILETYPE_NVRAM, 0, Machine->gamedrv->name, state, sizeof(state))) state[0] = 0;
  /* the core counts lamps in whole columns */
  coreGlobals.nLamps = 8 * (CORE_CUSTLAMPCOL + core_gameData->hw.lampCol);
  coreGlobals.nSolenoids = FAST_FIRSTCUSTSOL - 1 + FAST_NCUSTSOLS;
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
  info.pack = zip;
  info.state = state[0] ? state : NULL;
  info.godot = fast_game()->godot;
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

MACHINE_DRIVER_START(fast)
  MDRV_IMPORT_FROM(PinMAME)
  MDRV_CORE_INIT_RESET_STOP(fast, NULL, fast)
  MDRV_CPU_ADD_TAG("mcpu", FAST, FAST_CPU_HZ)
  MDRV_CPU_MEMORY(fast_readmem, fast_writemem)
  MDRV_CPU_VBLANK_INT(fast_vblank, 1)
  MDRV_CPU_PERIODIC_INT(fast_io, FAST_IO_HZ)
  MDRV_SWITCH_UPDATE(fast)
  MDRV_SWITCH_CONV(fast_sw2m, fast_m2sw)
  MDRV_LAMP_CONV(fast_lamp2m, fast_m2lamp)
  MDRV_SCREEN_SIZE(FAST_WIDTH, FAST_HEIGHT0 + FAST_HEIGHT1)
  MDRV_VISIBLE_AREA(0, FAST_WIDTH - 1, 0, FAST_HEIGHT0 + FAST_HEIGHT1 - 1)
  MDRV_VIDEO_ATTRIBUTES(VIDEO_TYPE_RASTER | VIDEO_RGB_DIRECT | VIDEO_NEEDS_6BITS_PER_GUN)   /* 32-bit colour, as the game's */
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
#define FAST_LAMPCOLS ((FAST_LAMPS + 7) / 8 - CORE_CUSTLAMPCOL)
#if CORE_CUSTLAMPCOL + FAST_LAMPCOLS > CORE_MAXLAMPCOL
#error "the FAST games' lamps need CORE_MAXLAMPCOL 120 or more (src/wpc/core.h)"
#endif
#define FAST_CORE \
  { GEN_FAST, fast_lcd, \
    { FLIP_SW(FLIP_L | FLIP_UR) | FLIP_SOL(FLIP_L | FLIP_UR), 0, FAST_LAMPCOLS, FAST_NCUSTSOLS, 0, 0, 0, 0, fast_getSol, NULL, fast_getMech } }

/*-------------------------------------------------------------------
/ Labyrinth (Barrels of Fun, 2025)
/ The game is a Godot 4.4.1 project on a FAST Neuron (firmware 02.25, which the game checks) with four
/ I/O boards in its loop (FP-I/O-0024, 0804, 3208, 1616: 80 switches, 36 drivers), the Neuron's own LEDs (56)
/ and a board of 128 playfield LEDs and six servos (b4); the topper's board (b5: 27 LEDs, on 0, 32, 64 and 96-119,
/ lamps 577 on; the game's servos 4 and 5, FROGGY and SNARF) answers too, as on a machine with the topper. One 1280x1110 window: its 1280x720
/ score screen on top (display 0), the playfield's 1280x390 screen below it (display 1).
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
  FAST_CORE, "labyrinth", "4.4.1", 1280, 1110, 2, { { 0, 0, 1280, 720 }, { 0, 720, 1280, 390 } },
  { { 15, 22, 59, 60, -1, 23, -1, 43 }, 0, 14, 20, 13, { 5, 6, 7, 4 } },
  { { 14, 15 }, { 12, 13 }, { 25, 26 } },
  "12 32 33 34 35 36",
  { "GDCraze_linux_20260130.x86_64", 0xfe961108, 0x99ecb91c }   /* SHA-1 58e98b75805c3a3dbefd86369d18f6e7662ed752 */
};
static void init_labyrinth(void) { core_gameData = &labyrinthGameData.core; }
ROM_START(labyrinth_260130)
  ROM_REGION(0x00001000, REGION_USER1, 0)
ROM_END
CORE_GAMEDEF(labyrinth, 260130, "Labyrinth (2026.01.30)", 2025, "Barrels of Fun", fast, 0)

#endif /* HAS_FAST */
