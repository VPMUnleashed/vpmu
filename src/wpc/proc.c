// license:BSD-3-Clause

/************************************************************************************************
  P-ROC - the PC games on Multimorphic's P-ROC and P3-ROC boards (procgame, SkeletonGame)

  The game is a program on a PC in the cabinet - Python, the maker's own code on procgame - that drives
  the playfield through one USB board, the P-ROC or P3-ROC, with PDB driver boards (PD-16) and PD-LED
  boards behind it, and servos on the P3-ROC's I2C bus. Its LCD may be a program of its own, or the
  game draws it in windows of its own (PySDL2). src/proc runs them as the maker ships them: the game
  under our Python host (proc_host.py, beside this library) with the set's Python, and a display
  program under our Unity host (spooky_host.exe), both started as this machine's children. The game's libpinproc reaches the board through our stand-in for the USB
  chip's library (ftd2xx.dll on Windows, beside this library), which carries its bytes to the board's
  model in src/proc, which this driver connects to PinMAME. The display draws in a window of its own,
  which the host parks out of sight and takes each frame from: PinMAME's screen shows them. A game that
  draws its own windows has them kept hidden by the Python host, which takes each frame as the game
  shows it.

  A set is <set>.zip on PinMAME's ROM path (proc_public.h): the maker's update as the cabinet has it below
  /game/code (game/code/...), or below the title's own folder there (game/houdini/...). On Windows the
  game runs from the zip as it is, nothing unpacked; what it runs on is once beside this library, put
  there by VPMU's ROM builder: Python with the games' packages (python/) and, for a Unity display,
  Unity's player for Windows (unity/<Unity version>/). A folder <set>/ of the user's own is used as it
  is. The ROMs are a few of the maker's own files there, which name the version. What the game writes
  goes in PinMAME's nvram/<set>/, the hosts' and the players' logs and temporary files in vpmu/ there.

  PinMAME numbers:
    switches 0-127    the board's switches by the game's numbers (SDn is switch n), logical: active is a
                      ball there or a button pressed. The game's NC switches (optos) are inverted to the
                      board, as they are wired, so a table sets them the right way round. The flipper
                      buttons and EOS switches (each title's own, proc_tGameData) sit in PinMAME's flipper
                      column, so the flipper keys reach them
    solenoids 1-32    drivers 32-63 (the first PDB driver numbers), as driver - 31
    solenoid 33       GAME ON, as SAM's and Spike's: on while the game has its flipper rules on the board
    solenoids 51-66   drivers 64-79, or the drivers a title lists (cust: Houdini's direct drivers 1-5)
    lamps 1-n         the PD-LED boards' outputs: output o of the title's k-th board (counted from 0) is lamp
                      84k + o + 1, its brightness: as the game sends it, or the other way round for a title
                      whose game sends 255 for off (pdled_invert); 0 until the game writes to the board.
                      Then the PCA9685 LED chips on the I2C bus a title lists (leds): channel c of its j-th
                      chip is lamp (its PD-LED lamps) + 16j + c + 1, how much it lights: its PWM on-time, 0-1
    mech 0-15         the servos on the PCA9685's channels 0-15: the pulse width (microseconds) each was
                      last driven with, which is where it sits; -1 before the game drove it. The log has
                      each move (PROC_SERVOLOG of them a run)
  Coils and LEDs are levels: modulated outputs hold them as 0-1 (a held flipper's patter as its duty),
  the solenoid and lamp bits say whether they are on at all.
************************************************************************************************/

#include "driver.h"
#include "core.h"
#include "cpuintrf.h"
#include "usrintrf.h"
#include "proc.h"
#include "../proc/proc_public.h"
#include "../proc/proc_original.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

#if HAS_PROC

#define PROC_CPU_HZ       1000000
#define PROC_IO_HZ        1000   /* the board's I/O every millisecond */
#define PROC_SWITCHES     128
#define PROC_NONE         -2     /* in a title's list of drivers (sols, cust): a solenoid with none; -1 ends it */
#define PROC_FIRSTDRIVER  32     /* solenoid 1 */
#define PROC_DRIVERS      48     /* drivers 32-79 */
#define PROC_GAMEONSOL    33
#define PROC_GAMEONBIT    0x10   /* its bit in solenoids2, where the core takes SAM's */
#define PROC_FIRSTCUSTSOL CORE_FIRSTCUSTSOL /* 51: drivers 64-79 */
#define PROC_NCUSTSOLS    16
#define PROC_PDLEDS       8      /* PD-LED boards a title lists */
#define PROC_PDLEDOUTS    84     /* each one's outputs */
#define PROC_LEDOUTS      16     /* a PCA9685 LED chip's channels */
#define PROC_SERVOS       16
#define PROC_NC           64
#define PROC_COILSHOW_MS  40.0   /* the least time a pulse shows to a table (proc_sync_coils) */
#define PROC_WIDTH        1366   /* PinMAME's screen: the game's LCD at its own size, so its rows are copied (a frame of
                                    another size is fitted by nearest pixel). Most games' */
#define PROC_HEIGHT       768
#define PROC_WIDTHA       1368   /* Alice Cooper's Nightmare Castle's (machine driver proc_1368) */
#define PROC_WIDTHR       1280   /* Rick and Morty's (machine driver proc_720) */
#define PROC_HEIGHTR      720
#define PROC_WIDTHF       1920   /* Galactic Tank Force's (machine driver proc_1080) */
#define PROC_HEIGHTF      1080
#define PROC_WIDTH2       640    /* a game's second window (Houdini's marquee), below the first: display 1 */
#define PROC_HEIGHT2      480
#define PROC_WIDTHF2      800    /* the same below a 1920x1080 LCD (Barry O's BBQ Challenge's, in its playfield) */
#define PROC_SIDE2        480    /* a square second window, below a wide display: machine driver proc_wide2 */
#define PROC_WIDTHW       1366   /* a wide display's screen (machine driver proc_wide): The Big Lebowski's */
#define PROC_HEIGHTW      512
#define PROC_WIDTHD       1932   /* a dot display's window (machine driver proc_wpc): Bride of Pinbot 2.0's at its
                                    own defaults, 128x32 dots at 14 px + 70 px each side (another is scaled to it) */
#define PROC_HEIGHTD      588

/* A title's switch numbers PinMAME's keys reach, and its flippers' drivers */
typedef struct {
  int flip[8];      /* left button, right button, left EOS, right EOS, then the same for the upper flippers (-1: none) */
  int flipCoil[8];  /* main and hold drivers: lower left, lower right, upper left, upper right (-1: none) */
  int coin, start, launch, tilt;
  int menu[4];      /* the service buttons: exit, down, up, enter */
} proc_tSwitches;

/* A stepper motor the board's outputs drive (Dutch Pinball's): a step on each rise of its step input, an aux port data
   line (the program the game runs there) or a driver (a patter); its direction and mode lines are drivers. Where it
   is, in the game's own units (0 to max), sets the switches along its travel, and is mech 16 + its number for a table.
   It goes a little past either end, where it stops; or, one that turns round (a crank), it goes on past max, as 0 */
#define PROC_STEPPERS 4
#define PROC_TOPPERMECH (PROC_SERVOS + PROC_STEPPERS)   /* mechs 20-23 */
#define PROC_FAR      0x3fffffff   /* a zone's end beyond the travel */
typedef struct {
  int aux;            /* the step input: the aux port's data line 0-7; -1: the driver 'step' */
  int step;
  int dir, dir_up;    /* the direction driver; dir_up 1: on moves it toward max, 0: toward 0 */
  int enable;         /* a driver that, on, holds it (its steps do nothing); -1: none */
  int mode[3];        /* its mode lines M0-M2 (-1: none): a step moves it 1 << (shift - M0 - 2 M1 - 4 M2 on) units */
  int shift;
  int max, start;     /* its travel (0 ends the list) and where it is at power-up */
  struct { int sw, lo, hi; } zones[4];   /* a switch closed while it is within lo-hi; -1 ends (a switch may be in two) */
  int round;          /* 1: it turns round, max a turn: where it is is 0 to max, on either way */
} proc_tStepper;

typedef struct {
  core_tGameData core;
  int p_roc;             /* 1: a P-ROC; 0: a P3-ROC */
  const char *start;     /* the game's start in its code folder: module:function:argument */
  const char *display;   /* its Unity display's folder below code/; NULL: none */
  int display_port;      /* where the game reaches the display */
  int width, height;     /* the display's window */
  const char *folders;   /* the cabinet's folders below /game that the game writes in, space-separated */
  proc_tSwitches sw;
  int nc[PROC_NC];       /* the switches the board sees inverted (NC switches), -1 ends */
  int pdled[PROC_PDLEDS];/* the PD-LED boards' addresses in lamp order, -1 ends */
  int pdled_invert;      /* 1: the game sends each LED output as 255 - its brightness (255 is off) */
  int servos;            /* the PCA9685's I2C address; -1: none */
  const char *code;      /* the cabinet's folder below /game the game is in; NULL: code */
  const char *screens;   /* a game that draws its own windows: their sizes ("1366x768 640x480"), the first on
                            PinMAME's screen; NULL: none (proc_public.h) */
  const char *config;    /* the cabinet's own settings file, made at the first boot (proc_public.h); NULL: none */
  const int *cust;       /* the drivers PinMAME's solenoids 51 on show, -1 ends; NULL: drivers 64-79 */
  const int *leds;       /* the PCA9685 LED chips' I2C addresses in lamp order (16 lamps each), -1 ends; NULL: none */
  const char *unity;     /* the Unity version of the display (proc_public.h); NULL: none */
  const int *sols;       /* the drivers PinMAME's solenoids 1-32 show, -1 ends; NULL: drivers 32-63 */
  const proc_tStepper *steppers; /* its stepper motors, a max of 0 ends; NULL: none */
  int wpc;               /* 1: a P-ROC in a Williams WPC machine (machine driver proc_wpc): the board is set for WPC,
                            and PinMAME numbers its switches, lamps and GI as WPC's (proc_wpc_board); sw and nc hold
                            PinMAME's switch numbers */
  int helmet;            /* a WPC title's helmet (Bride of Pinbot's): 16 lights on a shift register that the game
                            clocks through C25 (data, driver 64) and C26 (clock, driver 65), shown as lamps 91-98 and
                            101-108, a light on where the data coil was off, as PinMAME's own Bride of Pinbot */
  int fpga;              /* the board's FPGA version, version << 16 | revision, as the cabinet's: its switch events'
                            layout follows it (proc_public.h); 0: 2.6 */
  const char *python;    /* the game's Python, VPMU's own beside the library (proc_public.h): "3.14"; NULL: 2.7 */
  const char *display_version; /* the version of the maker's display program the game is made for, which VPMU's
                            display draws as (proc_public.h): "1.7.1"; NULL: 1.1.3, Hot Wheels' */
  const char *display_program; /* the maker's display program in the set's game folder, which draws and plays on Windows
                            in place of VPMU's display (proc_public.h): "/apiav"; NULL: VPMU's */
} proc_tGameData;

static const proc_tGameData *proc_game(void) { return (const proc_tGameData *)core_gameData; }

/* the driver behind output i of proc_sync_coils: 0-31 are solenoids 1-32 (the title's sols list, else drivers
   32-63), 32 on the custom solenoids 51 on (the title's cust list, else drivers 64-79); -1: none */
static int proc_driver(int i)
{
  const int *c = proc_game()->cust, *s = proc_game()->sols;
  int k;
  if (i < 32 && s) {
    for (k = 0; k < i; k++) if (s[k] == -1) return -1;
    return s[i] < 0 ? -1 : s[i];
  }
  if (i < 32) return PROC_FIRSTDRIVER + i;
  if (!c) return 64 + i - 32;
  for (k = 0; k < i - 32; k++) if (c[k] == -1) return -1;
  return c[i - 32] < 0 ? -1 : c[i - 32];
}

static struct {
  int running, warned;
  int original;          /* the menu's original game plays on VPX's PinMAME (proc_original.h): the machine shows its
                            outputs, and it gets the switches instead of the board */
  UINT8 nc[PROC_SWITCHES];
  UINT8 swState[PROC_SWITCHES];
  UINT32 swSeen[PROC_SWITCHES];
  UINT8 swAgain[PROC_SWITCHES];
  int mech[PROC_SERVOS];
  UINT32 coilPulses[PROC_DRIVERS];
  UINT8 coilWasOn[PROC_DRIVERS];
  UINT8 coilLevel[PROC_DRIVERS];     /* the level PinMAME shows: the board's, a pulse held on */
  double coilShowUntil[PROC_DRIVERS];
  double frameAt;                    /* when this frame of emulated time started (proc_vblank) */
  unsigned frames;
  int lcdShown;                      /* the screen has had a frame of the display's */
  int lcdShown2;                     /* and the second window's part of it */
  int lcdCalled, lcdCalled2;         /* their renderers have run (core_video_unchanged) */
  unsigned servoMoves;               /* servo moves logged this run */
  double stepRises[PROC_STEPPERS];   /* a stepper's step input's rises when it last moved */
  double stepPos[PROC_STEPPERS];     /* where it is */
  double stepLast[PROC_STEPPERS];    /* when it last took a step */
  int stepSw[PROC_STEPPERS][4];      /* the switch of each zone as last set */
  int stepMoving[PROC_STEPPERS];     /* as last logged */
  unsigned stepMoves;                /* stepper moves logged this run */
} locals;
#define PROC_SERVOLOG 2000

#ifdef LIBPINMAME
extern void libpinmame_log_info(const char *format, ...);
static void proc_log(const char *line) { libpinmame_log_info("P-ROC: %s", line); }
#else
static void proc_log(const char *line) { logerror("P-ROC: %s\n", line); }
#endif

static double proc_now(void) { return timer_get_time() * 1000.0; }

/*-------------------------------------------------
/  the CPU: the clock for the board's I/O
/-------------------------------------------------*/
int proccpu_ICount;

void proccpu_init(void) {}
void proccpu_reset(void *param) { (void)param; }
void proccpu_exit(void) {}

int proccpu_execute(int cycles)
{
  proccpu_ICount = 0;
  return cycles;
}

/* cpuintrf_init_cpu() refuses a CPU without a context, though this one has none */
unsigned proccpu_get_context(void *dst) { (void)dst; return sizeof(void *); }
void proccpu_set_context(void *src) { (void)src; }
unsigned proccpu_get_reg(int regnum) { (void)regnum; return 0; }
void proccpu_set_reg(int regnum, unsigned val) { (void)regnum; (void)val; }
void proccpu_set_irq_line(int irqline, int state) { (void)irqline; (void)state; }
void proccpu_set_irq_callback(int (*callback)(int irqline)) { (void)callback; }

const char *proccpu_info(void *context, int regnum)
{
  (void)context;
  switch (regnum) {
  case CPU_INFO_NAME: return "P-ROC";
  case CPU_INFO_FAMILY: return "PC (the game's own process)";
  case CPU_INFO_VERSION: return "1.0";
  case CPU_INFO_FILE: return __FILE__;
  case CPU_INFO_CREDITS: return "the P-ROC board's model";
  }
  return "";
}

unsigned proccpu_dasm(char *buffer, unsigned pc) { (void)pc; strcpy(buffer, "???"); return 4; }

static MEMORY_READ32_START(proc_readmem)
  { 0x00000000, 0x00000003, MRA32_NOP },
MEMORY_END

static MEMORY_WRITE32_START(proc_writemem)
  { 0x00000000, 0x00000003, MWA32_NOP },
MEMORY_END

/*-------------------------------------------------
/  switch numbers <-> PinMAME's matrix (16 columns of 8)
/    0-127 matrix entries 0-127, except that the title's flipper switches and the numbers 88-95 trade
/          places: the flipper switches go to column 11, PinMAME's flipper column
/-------------------------------------------------*/
static int proc_flipSlot(int k)
{
  static const int slot[8] = { 3, 1, 2, 0, 7, 5, 6, 4 }; /* entry 88 + k holds flip[slot[k]] */
  return proc_game()->sw.flip[slot[k]];
}

static int proc_swap(int n)
{
  int k;
  for (k = 0; k < 8; k++) {
    const int flip = proc_flipSlot(k);
    if (flip < 0) continue;
    if (n == flip) return 88 + k;
    if (n == 88 + k) return flip;
  }
  return n;
}

static int proc_sw2m(int no) { return no >= 0 && no < PROC_SWITCHES ? proc_swap(no) : 127; }
static int proc_m2sw(int col, int row) { const int m = col * 8 + row; return m < PROC_SWITCHES ? proc_swap(m) : -1; }

/* lamp n <-> matrix entry n - 1; the core passes and expects matrix columns counted from 1 */
static int proc_lamp2m(int no) { return no + 7; }
static int proc_m2lamp(int col, int row) { return (col - 1) * 8 + row + 1; }

/*-------------------------------------------------
/  a WPC title's numbers (machine driver proc_wpc), as WPC's own (wpc.c): switch and lamp <col><row> is matrix entry
/  col * 8 + row - 1. The board's switch for an entry, as libpinproc numbers a WPC machine's: the dedicated switches
/  1-8 (column 0, SD1-SD8) are 8-15, the matrix 11-88 is 32 + 16 (col - 1) + row - 1, the flipper column's 111-118
/  (Fliptronics, SF1-SF8) are 0-7. Its lamp <col><row> is driver 80 + 8 (col - 1) + row - 1, GI string n (1-5)
/  driver 71 + n. A machine from before Fliptronics (its flipper buttons matrix switches: Bride of Pinbot's 11 and
/  12) has no SF1-SF8: the board reads them open, whatever a table sets in the flipper column (WPC.VBS's flipper
/  keys set swLRFlip 112 and swLLFlip 114 there too). A PinMAME on the board takes SF1-SF8 for its flipper buttons
/  (PinMAME's P-ROC code, set_swState), so with them closed its core made flipper solenoids of them, and the right
/  one is what its P-ROC code drives a pre-Fliptronics machine's flipper relay with (wpc.c, solNum 44)
/-------------------------------------------------*/
static int proc_wpc_sw2m(int no) { return (no / 10) * 8 + (no % 10 - 1); }
static int proc_wpc_m2sw(int col, int row) { return col * 10 + row + 1; }
static int proc_wpc_fliptronics(void)
{
  const int f = proc_game()->sw.flip[0];
  return f > 0 && proc_wpc_sw2m(f) / 8 == CORE_FLIPPERSWCOL;
}

static int proc_wpc_board(int m)
{
  const int col = m / 8, row = m % 8;
  if (m < 0) return -1;
  if (col == 0) return 8 + row;
  if (col <= 8) return 32 + 16 * (col - 1) + row;
  if (col == CORE_FLIPPERSWCOL) return proc_wpc_fliptronics() ? row : -1;
  return -1;
}

/* The switches the I/O keeps in step, by an index 0-127: a title's switch i is the board's switch i, PinMAME's
   switch number i (matrix entry proc_sw2m(i)); a WPC title's index i is matrix entry i, its PinMAME number and
   board switch as above (-1: none) */
static int proc_sw_number(int i) { return proc_game()->wpc ? proc_wpc_m2sw(i / 8, i % 8) : i; }
static int proc_sw_board(int i) { return proc_game()->wpc ? proc_wpc_board(i) : i; }
static int proc_sw_entry(int i) { return proc_game()->wpc ? i : proc_sw2m(i) & 127; }
/* the index of one of the title's switch numbers (sw, nc) */
static int proc_sw_index(int no) { return proc_game()->wpc ? (no > 0 ? proc_wpc_sw2m(no) : -1) : no; }

/*-------------------------------------------------
/  the cabinet keys
/-------------------------------------------------*/
#define PROC_COMPORTS \
  PORT_START /* 2: CORE_COREINPORT */ \
    COREPORT_BITDEF(  0x0001, IPT_COIN1,        IP_KEY_DEFAULT) \
    COREPORT_BITDEF(  0x0002, IPT_START1,       IP_KEY_DEFAULT) \
    COREPORT_BIT(     0x0004, "Launch",         KEYCODE_ENTER) \
    COREPORT_BIT(     0x0008, "Tilt",           KEYCODE_INSERT) \
    COREPORT_BIT(     0x0010, "Service Exit",   KEYCODE_7) \
    COREPORT_BIT(     0x0020, "Service Down",   KEYCODE_8) \
    COREPORT_BIT(     0x0040, "Service Up",     KEYCODE_9) \
    COREPORT_BIT(     0x0080, "Service Enter",  KEYCODE_0)

static SWITCH_UPDATE(proc)
{
  const proc_tSwitches *sw = &proc_game()->sw;
  int i;
  if (!inports) return;
  if (sw->coin >= 0) core_setSw(sw->coin, inports[CORE_COREINPORT] & 0x0001);
  if (sw->start >= 0) core_setSw(sw->start, inports[CORE_COREINPORT] & 0x0002);
  if (sw->launch >= 0) core_setSw(sw->launch, inports[CORE_COREINPORT] & 0x0004);
  if (sw->tilt >= 0) core_setSw(sw->tilt, inports[CORE_COREINPORT] & 0x0008);
  for (i = 0; i < 4; i++) if (sw->menu[i] >= 0) core_setSw(sw->menu[i], inports[CORE_COREINPORT] & (0x0010 << i));
}

/*-------------------------------------------------
/  the I/O
/-------------------------------------------------*/
/* A table sets switches from its own thread, and VPX runs a frame's physics in a burst: a fast ball
   through a trigger closes and opens it within a fraction of a millisecond, between two looks here.
   The core counts each change, so such a closure still reaches the board - active, then inactive */
static volatile UINT32 proc_swChanges[128];

static void proc_swChanged(int m)
{
  if (m >= 0 && m < 128) proc_swChanges[m]++;
}

/* a switch by its number, as the table has it: what the original game is told (proc_original.h) */
static int proc_original_get_sw(int no) { return core_getSw(no) ? 1 : 0; }

/* switch index i (proc_sw_board) to the board as it is wired: an NC switch is open while active */
static void proc_board_switch(int i, int active, double now)
{
  const int n = proc_sw_board(i);
  if (locals.original) {   /* active or not: its PinMAME knows itself which switches are normally closed */
    proc_original_switch(proc_sw_number(i), active);
    return;
  }
  if (n >= 0) proc_pinmame_set_switch(n, active ^ locals.nc[i], now);
}

static void proc_sync_switches(double now)
{
  int i;
  for (i = 0; i < PROC_SWITCHES; i++) {
    /* the count, then the level. core_setSw clears the bit, sets the level and only then counts, so
       a level that disagrees with the count's parity is a change half made: it waits for the next look */
    const UINT32 changes = proc_swChanges[proc_sw_entry(i)];
    const UINT8 active = core_getSw(proc_sw_number(i)) ? 1 : 0;
    const int moved = active != locals.swState[i];
    if (moved != (int)((changes - locals.swSeen[i]) & 1) && !locals.swAgain[i]) {
      locals.swAgain[i] = 1;
      continue;
    }
    locals.swAgain[i] = 0;
    if (moved) {
      locals.swState[i] = active;
      proc_board_switch(i, active, now);
    } else if (changes != locals.swSeen[i]) { /* changed and changed back since the last look */
      proc_board_switch(i, !active, now);
      proc_board_switch(i, active, now);
    }
    locals.swSeen[i] = changes;
  }
}

/* a flipper's coils: main or hold driven - a held flipper's patter counts as on throughout, so the core's
   flipper outputs stay on while it is held */
static int proc_flipper_on(int k, double now)
{
  const int *c = &proc_game()->sw.flipCoil[2 * k];
  return (c[0] >= 0 && proc_pinmame_driver_level(c[0], now)) || (c[1] >= 0 && proc_pinmame_driver_level(c[1], now));
}

/* PinMAME runs a video frame of emulated time (16.7 ms) in one burst, then waits for real time to
   catch up. The game's commands arrive during the wait and are taken at the start of the next burst,
   so a pulse shorter than a frame goes on and off within one burst, and a table, which reads the coils
   in real time, almost never sees it. So a pulse shows for PROC_COILSHOW_MS of emulated time at least:
   still on at the end of two frames, it is there for about two frames of real time. A pulse the game
   repeats within that time shows as one. The board, and so the game, keeps the real timing.
   The burst also runs up to a frame ahead of real time, so a pulse the board ends by its own clock (the game's pulse
   time) went off in the burst its end falls in: a table saw it up to a frame short, in whole frames (Bride of
   Pinbot 2.0's lock post, 110 ms, showed for 100 and its ball did not get past). Such a pulse stays on to the end of
   that burst, so a table sees it for at least the game's time, up to a frame more. A pulse the game itself turns off,
   patter and schedules show as the board has them */
static void proc_show_coil(int i, unsigned level, double now, UINT32 *sols)
{
  const int sol = i < 32 ? i + 1 : PROC_FIRSTCUSTSOL + i - 32;
  if (level && !locals.coilWasOn[i]) {
    locals.coilPulses[i]++;
    locals.coilShowUntil[i] = now + PROC_COILSHOW_MS;
  }
  locals.coilWasOn[i] = level != 0;
  if (level) locals.coilLevel[i] = (UINT8)level;
  else if (now >= locals.coilShowUntil[i]) locals.coilLevel[i] = 0;
  coreGlobals.physicOutputState[CORE_MODOUT_SOL0 + sol - 1].value = locals.coilLevel[i] / 255.0f;
  if (locals.coilLevel[i] && sol <= 32) *sols |= CORE_SOLBIT(sol);
}

/* The same outputs while the menu's original game plays (proc_original.h). It has VPinMAME's solenoid numbers:
   1-32 are the machine's own, 45-48 its flipper coils, 31 its GAME ON */
static void proc_sync_original_coils(double now)
{
  int i;
  const int gameOn = proc_original_solenoid(31) > 0.0f;
  UINT32 sols = 0, sols2 = coreGlobals.solenoids2 & ~(UINT32)(CORE_LLFLIPSOLBITS | CORE_LRFLIPSOLBITS | CORE_ULFLIPSOLBITS | CORE_URFLIPSOLBITS | PROC_GAMEONBIT);
  for (i = 0; i < PROC_DRIVERS; i++)
    proc_show_coil(i, i < 32 ? (unsigned)(proc_original_solenoid(i + 1) * 255.0f + 0.5f) : 0, now, &sols);
  if (proc_original_solenoid(sLLFlip) > 0.0f || proc_original_solenoid(sLLFlipPow) > 0.0f) sols2 |= CORE_LLFLIPSOLBITS;
  if (proc_original_solenoid(sLRFlip) > 0.0f || proc_original_solenoid(sLRFlipPow) > 0.0f) sols2 |= CORE_LRFLIPSOLBITS;
  if (gameOn) sols2 |= PROC_GAMEONBIT;
  coreGlobals.solenoids = coreGlobals.pulsedSolState = sols;
  coreGlobals.solenoids2 = sols2;   /* once, as below */
  coreGlobals.physicOutputState[CORE_MODOUT_SOL0 + PROC_GAMEONSOL - 1].value = gameOn ? 1.0f : 0.0f;
}

static void proc_sync_coils(double now)
{
  int i;
  UINT32 sols = 0, sols2;
  const proc_tSwitches *sw = &proc_game()->sw;
  if (locals.original) {
    proc_sync_original_coils(now);
    return;
  }
  for (i = 0; i < PROC_DRIVERS; i++) {
    const int d = proc_driver(i);
    unsigned level = d >= 0 ? proc_pinmame_driver_level(d, now) : 0;
    if (!level && d >= 0 && proc_pinmame_pulse_ended(d, locals.frameAt, now)) level = 255;
    proc_show_coil(i, level, now, &sols);
  }
  coreGlobals.solenoids = coreGlobals.pulsedSolState = sols;
  /* written once, below: a table reads it from its own thread at any time, and bits cleared here to be set again a
     moment later would show it GAME ON and a held flipper going off and on */
  sols2 = coreGlobals.solenoids2 & ~(UINT32)(CORE_LLFLIPSOLBITS | CORE_LRFLIPSOLBITS | CORE_ULFLIPSOLBITS | CORE_URFLIPSOLBITS | PROC_GAMEONBIT);
  if (proc_flipper_on(0, now)) sols2 |= CORE_LLFLIPSOLBITS;
  if (proc_flipper_on(1, now)) sols2 |= CORE_LRFLIPSOLBITS;
  if (proc_flipper_on(2, now)) sols2 |= CORE_ULFLIPSOLBITS;
  if (proc_flipper_on(3, now)) sols2 |= CORE_URFLIPSOLBITS;
  /* A WPC machine from before Fliptronics has its flippers wired: the game turns only their relay on and off (solenoid 31),
     and while it is on, the cabinet's buttons drive the coils. PinMAME shows those as 45-48 in its WPC games too */
  if (proc_game()->wpc && !proc_wpc_fliptronics() && (sols & CORE_SOLBIT(31))) {
    if (core_getSw(sw->flip[0])) sols2 |= CORE_LLFLIPSOLBITS;
    if (core_getSw(sw->flip[1])) sols2 |= CORE_LRFLIPSOLBITS;
  }
  /* GAME ON: the game puts its flipper rules on the board while a ball is in play and takes them off
     when it drains, at a tilt and when the game ends. Only rules that drive a flipper's coil count: a game may
     have others on the buttons (Galactic Tank Force's attract mode flashes the topper from every switch) */
  {
    int gameOn = 0, k, c;
    for (k = 0; k < 2 && !gameOn; k++)
      if (sw->flip[k] >= 0) {
        const int i = proc_sw_index(sw->flip[k]), n = i >= 0 ? proc_sw_board(i) : -1;
        for (c = 0; c < 8 && n >= 0 && !gameOn; c++)
          if (sw->flipCoil[c] >= 0 && proc_pinmame_rule_drives(n, !locals.nc[i], sw->flipCoil[c])) gameOn = 1;
      }
    if (gameOn) sols2 |= PROC_GAMEONBIT;
    coreGlobals.solenoids2 = sols2;
    coreGlobals.physicOutputState[CORE_MODOUT_SOL0 + PROC_GAMEONSOL - 1].value = gameOn ? 1.0f : 0.0f;
  }
}

/* a stepper's switches along its travel, from where it is: a switch in two zones is closed in either */
static void proc_stepper_switches(int k, int force)
{
  const proc_tStepper *m = &proc_game()->steppers[k];
  const double pos = locals.stepPos[k];
  int z, y;
  for (z = 0; z < 4 && m->zones[z].sw >= 0; z++) {
    int on = 0;
    for (y = 0; y < z && m->zones[y].sw != m->zones[z].sw; y++) ;
    if (y < z) continue;   /* the switch's first zone sets it, from all of them */
    for (y = z; y < 4 && m->zones[y].sw >= 0; y++)
      if (m->zones[y].sw == m->zones[z].sw && pos >= m->zones[y].lo && pos <= m->zones[y].hi) on = 1;
    if (force || locals.stepSw[k][z] != on) {
      locals.stepSw[k][z] = on;
      core_setSw(m->zones[z].sw, on);
    }
  }
}

/* the steppers: each takes the steps its input has had since the last look, the way its direction and mode lines
   say now */
static void proc_sync_steppers(double now)
{
  const proc_tStepper *s = proc_game()->steppers;
  int k, j;
  for (k = 0; s && k < PROC_STEPPERS && s[k].max > 0; k++) {
    const proc_tStepper *m = &s[k];
    const double rises = m->aux >= 0 ? proc_pinmame_aux_rises(m->aux, now) : proc_pinmame_driver_rises(m->step, now);
    const double steps = rises - locals.stepRises[k];
    locals.stepRises[k] = rises;    /* fewer: the board started again */
    if (steps > 0 && !(m->enable >= 0 && proc_pinmame_driver(m->enable, now))) {
      const double slack = m->max / 100 + 1;
      const int up = (m->dir >= 0 && proc_pinmame_driver(m->dir, now)) == (m->dir_up != 0);
      int on = 0, shift;
      double pos;
      for (j = 0; j < 3; j++) if (m->mode[j] >= 0 && proc_pinmame_driver(m->mode[j], now)) on |= 1 << j;
      shift = m->shift - on;
      if (shift < 0) shift = 0;
      if (shift > 15) shift = 15;
      pos = locals.stepPos[k] + steps * (double)(1 << shift) * (up ? 1 : -1);
      if (m->round) {
        pos = fmod(pos, (double)m->max);
        if (pos < 0) pos += m->max;
      }
      else {
        if (pos < -slack) pos = -slack;
        if (pos > m->max + slack) pos = m->max + slack;
      }
      locals.stepPos[k] = pos;
      locals.stepLast[k] = now;
    }
    proc_stepper_switches(k, 0);
  }
}

static INTERRUPT_GEN(proc_io)
{
  if (locals.running) {
    const double now = proc_now();
    const int original = proc_game()->wpc ? proc_original_poll(now) : 0;
    if (original != locals.original) {
      int i;
      locals.original = original;
      proc_log(original ? "the original game has the machine: its outputs show, the switches go to it"
                        : "the board has the machine again");
      /* the board missed what moved meanwhile */
      if (!original) for (i = 0; i < PROC_SWITCHES; i++) proc_board_switch(i, locals.swState[i], now);
    }
    proc_sync_switches(now);
    proc_pinmame_pump(now);
    proc_sync_steppers(now);
    proc_sync_coils(now);
  }
}

static void proc_fill_lamps(UINT8 *matrix)
{
  const double now = proc_now();
  int k, o, j;
  /* a WPC title: the lamp matrix's drivers (proc_wpc_board), lamp <col><row> at matrix entry 8 (col - 1) + row - 1,
     how much of the time each is on; and the GI strings, as WPC's 0-8 */
  if (proc_game()->wpc && locals.original) {   /* the same entries as the original game has them, the helmet's 16 too */
    for (o = 0; o < 64 + (proc_game()->helmet ? 16 : 0); o++) {
      const float v = proc_original_lamp(o);
      coreGlobals.physicOutputState[CORE_MODOUT_LAMP0 + o].value = v;
      if (v > 0.0f) matrix[o / 8] |= 1 << (o % 8);
    }
    for (k = 0; k < coreGlobals.nGI; k++) {
      coreGlobals.gi[k] = proc_original_gi_wpc(k);
      coreGlobals.physicOutputState[CORE_MODOUT_GI0 + k].value = proc_original_gi(k);
    }
    return;
  }
  if (proc_game()->wpc) {
    for (o = 0; o < 64; o++) {
      const unsigned level = proc_pinmame_driver_level(80 + o, now);
      coreGlobals.physicOutputState[CORE_MODOUT_LAMP0 + o].value = level / 255.0f;
      if (level) matrix[o / 8] |= 1 << (o % 8);
    }
    if (proc_game()->helmet) {
      unsigned long long bits = 0;
      if (proc_pinmame_wpc_helmet(&bits))
        for (o = 0; o < 16; o++) {
          const int lit = !((bits >> o) & 1);
          coreGlobals.physicOutputState[CORE_MODOUT_LAMP0 + 64 + o].value = lit ? 1.0f : 0.0f;
          if (lit) matrix[8 + o / 8] |= 1 << (o % 8);
        }
    }
    for (k = 0; k < coreGlobals.nGI; k++) {
      const unsigned level = proc_pinmame_driver_level(72 + k, now);
      coreGlobals.gi[k] = (int)((level * 8 + 127) / 255);
      coreGlobals.physicOutputState[CORE_MODOUT_GI0 + k].value = level / 255.0f;
    }
    return;
  }
  for (k = 0; k < PROC_PDLEDS && proc_game()->pdled[k] >= 0; k++)
    for (o = 0; o < PROC_PDLEDOUTS; o++) {
      const int sent = proc_pinmame_pdled(proc_game()->pdled[k], o, now), lamp = PROC_PDLEDOUTS * k + o;
      const int v = sent < 0 ? 0 : proc_game()->pdled_invert ? 255 - sent : sent;
      coreGlobals.physicOutputState[CORE_MODOUT_LAMP0 + lamp].value = v > 0 ? v / 255.0f : 0.0f;
      if (v > 0) matrix[lamp / 8] |= 1 << (lamp % 8);
    }
  /* the LED chips' channels after them */
  for (j = 0; proc_game()->leds && proc_game()->leds[j] >= 0; j++)
    for (o = 0; o < PROC_LEDOUTS; o++) {
      const int on = proc_pinmame_led(proc_game()->leds[j], o), lamp = PROC_PDLEDOUTS * k + PROC_LEDOUTS * j + o;
      if (lamp >= coreGlobals.nLamps) return;
      coreGlobals.physicOutputState[CORE_MODOUT_LAMP0 + lamp].value = on > 0 ? on / 4096.0f : 0.0f;
      if (on > 0) matrix[lamp / 8] |= 1 << (lamp % 8);
    }
}

static void proc_sync_lamps(void)
{
  UINT8 matrix[CORE_MAXLAMPCOL];
  int i;
  memset(matrix, 0, sizeof(matrix));
  proc_fill_lamps(matrix);
  /* each column written once: a table reads them from its own thread, and must not see lit lamps go off in between */
  for (i = 0; i < CORE_MAXLAMPCOL; i++) coreGlobals.lampMatrix[i] = matrix[i];
}

static INTERRUPT_GEN(proc_vblank)
{
  char reason[256];
  int i;
  locals.frameAt = proc_now();
  if (locals.running) {
    proc_sync_lamps();
    for (i = 0; i < PROC_SERVOS; i++) {
      const int us = proc_game()->servos >= 0 ? proc_pinmame_servo_us(proc_game()->servos, i, NULL) : -1;
      if (us != locals.mech[i] && locals.servoMoves < PROC_SERVOLOG) {
        char line[96];
        snprintf(line, sizeof(line), "servo %d: %d us (was %d)%s", i, us, locals.mech[i],
          ++locals.servoMoves == PROC_SERVOLOG ? "; no more servo moves logged this run" : "");
        proc_log(line);
      }
      locals.mech[i] = us;
    }
    /* a stepper starts and stops (no step for 50 ms): where it is then */
    for (i = 0; proc_game()->steppers && i < PROC_STEPPERS && proc_game()->steppers[i].max > 0; i++) {
      const int moving = proc_now() - locals.stepLast[i] < 50.0;
      if (moving != locals.stepMoving[i] && locals.stepMoves < PROC_SERVOLOG) {
        char line[96];
        snprintf(line, sizeof(line), "stepper %d %s at %.0f of %d%s", i, moving ? "moves" : "stops", locals.stepPos[i],
          proc_game()->steppers[i].max, ++locals.stepMoves == PROC_SERVOLOG ? "; no more stepper moves logged this run" : "");
        proc_log(line);
      }
      locals.stepMoving[i] = moving;
    }
    /* the log: how the first minute goes, then once a minute */
    locals.frames++;
    if (locals.frames == 60 || locals.frames == 300 || locals.frames == 900 || locals.frames == 1800 || locals.frames % 3600 == 0) {
      char line[1400], counters[1100], tally[700];
      int k, at = 0;
      proc_pinmame_counters(counters, sizeof(counters));
      snprintf(line, sizeof(line), "%u frames run: %s", locals.frames, counters);
      proc_log(line);
      tally[0] = 0;
      for (k = 0; k < PROC_DRIVERS && at < (int)sizeof(tally) - 16; k++)
        if (locals.coilPulses[k]) {
          at += snprintf(tally + at, sizeof(tally) - at, "%s%dx%u", at ? " " : "", proc_driver(k), (unsigned)locals.coilPulses[k]);
          locals.coilPulses[k] = 0;
        }
      snprintf(line, sizeof(line), "drivers on since the last line (driver x times): %s", at ? tally : "none");
      proc_log(line);
    }
    if (locals.frames % 60 == 1 && proc_pinmame_preparing(reason, sizeof(reason)) >= 0)
      usrintf_showmessage_secs(2, "P-ROC: %s", reason);
    if (!locals.warned && !proc_pinmame_running(reason, sizeof(reason))) {
      locals.warned = 1;
      usrintf_showmessage_secs(30, "P-ROC: %s", reason);
      proc_log(reason);
    }
  }
  core_updateSw(0); /* the flippers are the board's own (FLIP_SOL) */
}

/* what the vblank took of it this frame: the host (a VPX table's GetMech) asks from its own thread. Mechs 0-15 are
   the servos (microseconds), 16-19 the steppers (where each is, in the game's units), 20-23 Alice Cooper's topper
   (proc_pinmame_topper: its lights, its brain, its wiper, the commands so far) */
static int proc_getMech(int mechNo)
{
  if (mechNo >= 0 && mechNo < PROC_SERVOS) return locals.mech[mechNo];
  if (mechNo >= PROC_SERVOS && mechNo < PROC_SERVOS + PROC_STEPPERS) return (int)locals.stepPos[mechNo - PROC_SERVOS];
  if (mechNo >= PROC_TOPPERMECH && mechNo < PROC_TOPPERMECH + 4) return proc_pinmame_topper(mechNo - PROC_TOPPERMECH);
  return 0;
}

/* the solenoids PinMAME numbers 51 on: drivers 64-79, or the title's own (proc_driver) */
static int proc_getSol(int solNo)
{
  if (solNo < PROC_FIRSTCUSTSOL || solNo >= PROC_FIRSTCUSTSOL + PROC_NCUSTSOLS) return 0;
  return locals.coilLevel[32 + solNo - PROC_FIRSTCUSTSOL]; /* as proc_sync_coils shows it */
}

/*-------------------------------------------------
/  PinMAME's screen: the game's LCD. The display draws in a window of its own; its host takes each frame
/  there and the subsystem hands the newest over (proc_pinmame_frame), scaled to this screen. Black until
/  the first; a frame not new leaves the screen as it is
/-------------------------------------------------*/
static PINMAME_VIDEO_UPDATE(proc_video)
{
  int r = -1;
  const int w = layout && layout->length ? layout->length : PROC_WIDTH, h = layout && layout->start ? layout->start : PROC_HEIGHT;
  (void)cliprect;
  if (bitmap->depth == 32 && bitmap->width >= w && bitmap->height >= h) {
    const int pitch = (int)(((UINT8 *)bitmap->line[1] - (UINT8 *)bitmap->line[0]) / 4);
    r = proc_pinmame_frame((unsigned int *)bitmap->line[0], pitch, w, h);
  }
  if (r > 0) locals.lcdShown = 1;
  else if (!locals.lcdShown) {
    struct rectangle own = { 0, w - 1, 0, h - 1 };   /* not a second window's part below */
    fillbitmap(bitmap, 0, &own);
  }
  if (locals.lcdCalled && (r == 0 || !locals.lcdShown)) core_video_unchanged(); /* the screen as before (none new, or still black): hosts skip it */
  locals.lcdCalled = 1;
}

static core_tLCDLayout proc_lcd[] = {
  {0, 0, PROC_HEIGHT, PROC_WIDTH, CORE_VIDEO, (genf *)proc_video, NULL},
  {0}
};

/* a 1368x768 LCD: machine driver proc_1368 */
static core_tLCDLayout proc_lcd1368[] = {
  {0, 0, PROC_HEIGHT, PROC_WIDTHA, CORE_VIDEO, (genf *)proc_video, NULL},
  {0}
};

/* a 1280x720 LCD: machine driver proc_720 */
static core_tLCDLayout proc_lcd720[] = {
  {0, 0, PROC_HEIGHTR, PROC_WIDTHR, CORE_VIDEO, (genf *)proc_video, NULL},
  {0}
};

/* a 1920x1080 LCD: machine driver proc_1080 */
static core_tLCDLayout proc_lcd1080[] = {
  {0, 0, PROC_HEIGHTF, PROC_WIDTHF, CORE_VIDEO, (genf *)proc_video, NULL},
  {0}
};

/* a game whose display is wider than it is high (The Big Lebowski's dot display): machine driver proc_wide */
static core_tLCDLayout proc_lcdw[] = {
  {0, 0, PROC_HEIGHTW, PROC_WIDTHW, CORE_VIDEO, (genf *)proc_video, NULL},
  {0}
};

/* a WPC title's dot display window (Bride of Pinbot 2.0's): machine driver proc_wpc */
static core_tLCDLayout proc_lcdd[] = {
  {0, 0, PROC_HEIGHTD, PROC_WIDTHD, CORE_VIDEO, (genf *)proc_video, NULL},
  {0}
};

/* a game with a second window of its own (Houdini's 640x480 marquee, a 480x480 screen): it goes below the
   first on PinMAME's screen, at its layout's place and size, as display 1 of its own for a table (Score View) */
static PINMAME_VIDEO_UPDATE(proc_video2)
{
  int r = -1;
  const int top = layout ? layout->top : PROC_HEIGHT;
  const int w = layout && layout->length ? layout->length : PROC_WIDTH2, h = layout && layout->start ? layout->start : PROC_HEIGHT2;
  (void)cliprect;
  if (bitmap->depth == 32 && bitmap->width >= w && bitmap->height >= top + h) {
    const int pitch = (int)(((UINT8 *)bitmap->line[1] - (UINT8 *)bitmap->line[0]) / 4);
    r = proc_pinmame_screen(1, (unsigned int *)bitmap->line[top], pitch, w, h);
  }
  if (r > 0) locals.lcdShown2 = 1;
  else if (!locals.lcdShown2 && bitmap->height >= top + h) {
    struct rectangle below = { 0, bitmap->width - 1, top, top + h - 1 };
    fillbitmap(bitmap, 0, &below);
  }
  if (locals.lcdCalled2 && (r == 0 || !locals.lcdShown2)) core_video_unchanged(); /* the screen as before (none new, or still black): hosts skip it */
  locals.lcdCalled2 = 1;
}

static core_tLCDLayout proc_lcd2[] = {
  {0, 0, PROC_HEIGHT, PROC_WIDTH, CORE_VIDEO, (genf *)proc_video, NULL},
  {PROC_HEIGHT, 0, PROC_HEIGHT2, PROC_WIDTH2, CORE_VIDEO, (genf *)proc_video2, NULL},
  {0}
};

/* a 1920x1080 LCD with an 800x480 display below it: machine driver proc_1080_2 */
static core_tLCDLayout proc_lcd1080_2[] = {
  {0, 0, PROC_HEIGHTF, PROC_WIDTHF, CORE_VIDEO, (genf *)proc_video, NULL},
  {PROC_HEIGHTF, 0, PROC_HEIGHT2, PROC_WIDTHF2, CORE_VIDEO, (genf *)proc_video2, NULL},
  {0}
};

/* a wide display with a square window below it (a 1366x512 LCD and a 480x480 screen): machine driver proc_wide2 */
static core_tLCDLayout proc_lcdw2[] = {
  {0, 0, PROC_HEIGHTW, PROC_WIDTHW, CORE_VIDEO, (genf *)proc_video, NULL},
  {PROC_HEIGHTW, 0, PROC_SIDE2, PROC_SIDE2, CORE_VIDEO, (genf *)proc_video2, NULL},
  {0}
};

/*-------------------------------------------------
/  the machine
/-------------------------------------------------*/
/* The set on PinMAME's ROM path, where PinMAME's loader finds its ROMs: the folder <set>/, and <set>.zip, which
   the library unpacks into that folder beside it (proc_public.h). The folder is named even when it is not there yet */
static int proc_find_set(char *folder, int folder_size, char *zip, int zip_size)
{
  const char *set = Machine->gamedrv->name;
  char name[64];
  int i, n = osd_get_path_count(FILETYPE_ROM);
  folder[0] = zip[0] = 0;
  snprintf(name, sizeof(name), "%s.zip", set);
  for (i = 0; i < n; i++) {
    if (!folder[0] && osd_get_path_info(FILETYPE_ROM, i, set) == PATH_IS_DIRECTORY && osd_get_full_path(FILETYPE_ROM, i, set, folder, folder_size)) folder[0] = 0;
    if (!zip[0] && osd_get_path_info(FILETYPE_ROM, i, name) == PATH_IS_FILE && osd_get_full_path(FILETYPE_ROM, i, name, zip, zip_size)) zip[0] = 0;
  }
  if (!folder[0] && zip[0] && (int)strlen(zip) < folder_size) {
    strcpy(folder, zip);
    folder[strlen(folder) - 4] = 0;
  }
  return folder[0] != 0;
}

static MACHINE_INIT(proc)
{
  static char set[1024], zip[1024], state[1024];
  const proc_tGameData *g = proc_game();
  proc_start_info info;
  char error[256];
  int i;

  memset(&locals, 0, sizeof(locals));
  for (i = 0; i < PROC_SERVOS; i++) locals.mech[i] = -1;
  /* the steppers where they are at power-up, and their switches so, as the board will have them */
  for (i = 0; g->steppers && i < PROC_STEPPERS && g->steppers[i].max > 0; i++) {
    locals.stepPos[i] = g->steppers[i].start;
    locals.stepLast[i] = -1000.0;
    proc_stepper_switches(i, 1);
  }
  for (i = 0; i < PROC_NC && g->nc[i] >= 0; i++) {
    const int k = proc_sw_index(g->nc[i]);
    if (k >= 0 && k < PROC_SWITCHES) locals.nc[k] = 1;
  }
  proc_pinmame_set_log(proc_log);
  locals.original = 0;
  if (g->wpc) proc_original_setup(proc_log, proc_original_get_sw, g->sw.start, g->sw.flip[0], g->sw.flip[1]);
  if (!proc_find_set(set, sizeof(set), zip, sizeof(zip))) {
    usrintf_showmessage_secs(30, "P-ROC: the set %s is not on the ROM path (a folder or a zip)", Machine->gamedrv->name);
    proc_log("the set is not on the ROM path (a folder or a zip)");
    return;
  }
  proc_log(set);
  if (zip[0]) proc_log(zip);
  /* what the game writes: a folder of its own in PinMAME's NVRAM folder */
  if (osd_get_full_path(FILETYPE_NVRAM, 0, Machine->gamedrv->name, state, sizeof(state))) state[0] = 0;
  /* the core counts lamps in whole columns: the PD-LED boards' outputs */
  coreGlobals.nLamps = 8 * (CORE_CUSTLAMPCOL + core_gameData->hw.lampCol);
  coreGlobals.nSolenoids = PROC_FIRSTCUSTSOL - 1 + PROC_NCUSTSOLS;
  coreGlobals.nGI = g->wpc ? CORE_MAXGI : 0;   /* a WPC title's GI strings 1-5 */
  /* the board only reports levels, which the I/O writes as the outputs' values: no integrator */
  core_set_pwm_output_driver_value(CORE_MODOUT_LAMP0, coreGlobals.nLamps);
  core_set_pwm_output_driver_value(CORE_MODOUT_SOL0, coreGlobals.nSolenoids);
  if (coreGlobals.nGI) core_set_pwm_output_driver_value(CORE_MODOUT_GI0, coreGlobals.nGI);
  /* what is active at rest - the trough's balls - starts so in PinMAME's matrix too: a table sets it */
  for (i = 0; i < PROC_SWITCHES; i++) {
    locals.swState[i] = core_getSw(proc_sw_number(i)) ? 1 : 0;
    locals.swSeen[i] = proc_swChanges[proc_sw_entry(i)];
  }
  core_swChangedHook = proc_swChanged;

  memset(&info, 0, sizeof(info));
  info.p_roc = g->p_roc;
  info.set = set;
  info.zip = zip[0] ? zip : NULL;
  info.state = state[0] ? state : NULL;
  info.start = g->start;
  info.display = g->display;
  info.display_port = g->display_port;
  info.width = g->width;
  info.height = g->height;
  info.folders = g->folders;
  info.code = g->code;
  info.screens = g->screens;
  info.config = g->config;
  info.unity = g->unity;
  info.wpc = g->wpc;
  info.helmet = g->helmet;
  info.fpga = g->fpga;
  info.python = g->python;
  info.display_version = g->display_version;
  info.display_program = g->display_program;
  if (!proc_pinmame_start(&info, error, sizeof(error))) {
    usrintf_showmessage_secs(30, "P-ROC: %s", error);
    proc_log(error);
    core_swChangedHook = NULL;
    return;
  }
  /* the board's switches as PinMAME has them, before the game asks */
  for (i = 0; i < PROC_SWITCHES; i++) proc_board_switch(i, locals.swState[i], proc_now());
  locals.running = 1;
  proc_log("the machine runs");
}

static MACHINE_STOP(proc)
{
  if (proc_game()->wpc) proc_original_stop();
  locals.original = 0;
  locals.running = 0;
  core_swChangedHook = NULL;
  proc_pinmame_stop();
}

/*-------------------------------------------------
/  sound: a game whose display program plays it (Hot Wheels) has VPMU's display (src/proc/av) mix it, here
/-------------------------------------------------*/
#define PROC_AUDIO_RATE 44100   /* the display's mixer's */
static int proc_stream = -1;

static void proc_snd_update(int num, INT16 **buffer, int length)
{
  (void)num;
  if (length <= 0) return;
  if (!proc_pinmame_sound(buffer[0], buffer[1], length)) {
    memset(buffer[0], 0, (size_t)length * sizeof(INT16));
    memset(buffer[1], 0, (size_t)length * sizeof(INT16));
  }
}

static int proc_sh_start(const struct MachineSound *msound)
{
  const char *names[] = { "P-ROC Left", "P-ROC Right" };
  const int vol[2] = { MIXER(100, MIXER_PAN_LEFT), MIXER(100, MIXER_PAN_RIGHT) };
  (void)msound;
  proc_stream = stream_init_multi(2, names, vol, PROC_AUDIO_RATE, 0, proc_snd_update);
  return proc_stream < 0;
}

static void proc_sh_stop(void) { proc_stream = -1; }

static struct CustomSound_interface proc_sndInt = { proc_sh_start, proc_sh_stop, 0 };

MACHINE_DRIVER_START(proc)
  MDRV_IMPORT_FROM(PinMAME)
  MDRV_CORE_INIT_RESET_STOP(proc, NULL, proc)
  MDRV_CPU_ADD_TAG("mcpu", PROC, PROC_CPU_HZ)
  MDRV_CPU_MEMORY(proc_readmem, proc_writemem)
  MDRV_CPU_VBLANK_INT(proc_vblank, 1)
  MDRV_CPU_PERIODIC_INT(proc_io, PROC_IO_HZ)
  MDRV_SWITCH_UPDATE(proc)
  MDRV_SWITCH_CONV(proc_sw2m, proc_m2sw)
  MDRV_LAMP_CONV(proc_lamp2m, proc_m2lamp)
  MDRV_SCREEN_SIZE(PROC_WIDTH, PROC_HEIGHT)
  MDRV_VISIBLE_AREA(0, PROC_WIDTH - 1, 0, PROC_HEIGHT - 1)
  MDRV_VIDEO_ATTRIBUTES(VIDEO_TYPE_RASTER | VIDEO_RGB_DIRECT | VIDEO_NEEDS_6BITS_PER_GUN)   /* 32-bit colour, as the display's */
  MDRV_SOUND_ADD(CUSTOM, proc_sndInt)
  MDRV_SOUND_ATTRIBUTES(SOUND_SUPPORTS_STEREO)
MACHINE_DRIVER_END

/* a game that draws two windows: PinMAME's screen holds the second below the first (proc_lcd2) */
MACHINE_DRIVER_START(proc2)
  MDRV_IMPORT_FROM(proc)
  MDRV_SCREEN_SIZE(PROC_WIDTH, PROC_HEIGHT + PROC_HEIGHT2)
  MDRV_VISIBLE_AREA(0, PROC_WIDTH - 1, 0, PROC_HEIGHT + PROC_HEIGHT2 - 1)
MACHINE_DRIVER_END

/* a game whose display is wide (proc_lcdw): The Big Lebowski's dots */
MACHINE_DRIVER_START(proc_wide)
  MDRV_IMPORT_FROM(proc)
  MDRV_SCREEN_SIZE(PROC_WIDTHW, PROC_HEIGHTW)
  MDRV_VISIBLE_AREA(0, PROC_WIDTHW - 1, 0, PROC_HEIGHTW - 1)
MACHINE_DRIVER_END

/* a wide display and a square window below it (proc_lcdw2) */
MACHINE_DRIVER_START(proc_wide2)
  MDRV_IMPORT_FROM(proc)
  MDRV_SCREEN_SIZE(PROC_WIDTHW, PROC_HEIGHTW + PROC_SIDE2)
  MDRV_VISIBLE_AREA(0, PROC_WIDTHW - 1, 0, PROC_HEIGHTW + PROC_SIDE2 - 1)
MACHINE_DRIVER_END

/* a P-ROC in a Williams WPC machine (proc_tGameData.wpc): WPC's switch and lamp numbers, and its dot display's window */
MACHINE_DRIVER_START(proc_wpc)
  MDRV_IMPORT_FROM(proc)
  MDRV_SWITCH_CONV(proc_wpc_sw2m, proc_wpc_m2sw)
  MDRV_LAMP_CONV(proc_wpc_sw2m, proc_wpc_m2sw)
  MDRV_SCREEN_SIZE(PROC_WIDTHD, PROC_HEIGHTD)
  MDRV_VISIBLE_AREA(0, PROC_WIDTHD - 1, 0, PROC_HEIGHTD - 1)
MACHINE_DRIVER_END

/* a 1368x768 LCD (proc_lcd1368) */
MACHINE_DRIVER_START(proc_1368)
  MDRV_IMPORT_FROM(proc)
  MDRV_SCREEN_SIZE(PROC_WIDTHA, PROC_HEIGHT)
  MDRV_VISIBLE_AREA(0, PROC_WIDTHA - 1, 0, PROC_HEIGHT - 1)
MACHINE_DRIVER_END

/* a 1280x720 LCD (proc_lcd720) */
MACHINE_DRIVER_START(proc_720)
  MDRV_IMPORT_FROM(proc)
  MDRV_SCREEN_SIZE(PROC_WIDTHR, PROC_HEIGHTR)
  MDRV_VISIBLE_AREA(0, PROC_WIDTHR - 1, 0, PROC_HEIGHTR - 1)
MACHINE_DRIVER_END

/* a game whose display program plays its sound: VPMU's display mixes it into PinMAME's sound (proc_sndInt) */
MACHINE_DRIVER_START(proc_snd)
  MDRV_IMPORT_FROM(proc)
MACHINE_DRIVER_END

/* the same with a 1920x1080 LCD (proc_lcd1080) */
MACHINE_DRIVER_START(proc_1080)
  MDRV_IMPORT_FROM(proc_snd)
  MDRV_SCREEN_SIZE(PROC_WIDTHF, PROC_HEIGHTF)
  MDRV_VISIBLE_AREA(0, PROC_WIDTHF - 1, 0, PROC_HEIGHTF - 1)
MACHINE_DRIVER_END

/* the same with a second display, 800x480, below it (proc_lcd1080_2) */
MACHINE_DRIVER_START(proc_1080_2)
  MDRV_IMPORT_FROM(proc_snd)
  MDRV_SCREEN_SIZE(PROC_WIDTHF, PROC_HEIGHTF + PROC_HEIGHT2)
  MDRV_VISIBLE_AREA(0, PROC_WIDTHF - 1, 0, PROC_HEIGHTF + PROC_HEIGHT2 - 1)
MACHINE_DRIVER_END

/*-------------------------------------------------
/  the games
/-------------------------------------------------*/
#define PROC_INPUT_PORTS(name) \
  INPUT_PORTS_START(name) \
    CORE_PORTS \
    PROC_COMPORTS \
  INPUT_PORTS_END

/* lamps: the PD-LED boards' outputs (or a title's LED chips' channels), in whole columns past the 8 standard ones */
#define PROC_COLS(lamps) (((lamps) + 7) / 8 > CORE_CUSTLAMPCOL ? ((lamps) + 7) / 8 - CORE_CUSTLAMPCOL : 0)
#define PROC_LAMPCOLS(boards) PROC_COLS(PROC_PDLEDOUTS * (boards))
#define PROC_CORE_N(lcd, cols, flippers) \
  { GEN_PROC, lcd, \
    { flippers, 0, cols, PROC_NCUSTSOLS, 0, 0, 0, 0, proc_getSol, NULL, proc_getMech } }
#define PROC_CORE(lcd, boards, flippers) PROC_CORE_N(lcd, PROC_LAMPCOLS(boards), flippers)
/* PROC_INIT_LCD: with another screen than proc_lcd (lcd, and its machine driver) */
#define PROC_INIT_LCD(name, lcd, boards, flippers, ...) \
  PROC_INPUT_PORTS(name) \
  static proc_tGameData name##GameData = { PROC_CORE(lcd, boards, flippers), __VA_ARGS__ }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }
#define PROC_INIT(name, boards, flippers, ...) PROC_INIT_LCD(name, proc_lcd, boards, flippers, __VA_ARGS__)
/* a game whose lamps are PCA9685 LED chips on the I2C bus, not PD-LED boards (proc_tGameData.leds) */
#define PROC_INIT_LEDS_LCD(name, lcd, chips, flippers, ...) \
  PROC_INPUT_PORTS(name) \
  static proc_tGameData name##GameData = { PROC_CORE_N(lcd, PROC_COLS(PROC_LEDOUTS * (chips)), flippers), __VA_ARGS__ }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }
#define PROC_INIT_LEDS(name, chips, flippers, ...) PROC_INIT_LEDS_LCD(name, proc_lcd, chips, flippers, __VA_ARGS__)
/* a game with a wide display: machine driver proc_wide */
#define PROC_INITW(name, boards, flippers, ...) \
  PROC_INPUT_PORTS(name) \
  static proc_tGameData name##GameData = { PROC_CORE(proc_lcdw, boards, flippers), __VA_ARGS__ }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }
/* a P-ROC in a Williams WPC machine (machine driver proc_wpc): WPC's numbers, its lamp matrix's 8 columns and
   two more, lamps 91-108 (a helmet's: proc_tGameData.helmet) */
#define PROC_INIT_WPC(name, flippers, ...) \
  PROC_INPUT_PORTS(name) \
  static proc_tGameData name##GameData = { PROC_CORE_N(proc_lcdd, PROC_COLS(80), flippers), __VA_ARGS__ }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }
/* a game with two windows of its own: machine driver proc2 */
#define PROC_INIT2(name, boards, flippers, ...) \
  PROC_INPUT_PORTS(name) \
  static proc_tGameData name##GameData = { PROC_CORE(proc_lcd2, boards, flippers), __VA_ARGS__ }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }
/* a wide display and a square window of the game's own: machine driver proc_wide2 */
#define PROC_INITW2(name, boards, flippers, ...) \
  PROC_INPUT_PORTS(name) \
  static proc_tGameData name##GameData = { PROC_CORE(proc_lcdw2, boards, flippers), __VA_ARGS__ }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }

/*-------------------------------------------------------------------
/ Alice Cooper's Nightmare Castle (Spooky Pinball, 2018)
/ A P3-ROC with two PD-16s (drivers 40-47 and 64-71 on board 5, 48-63 on board 6) and three PD-LED boards
/ (addresses 1-3, 84 LED outputs each: 252 lamps); servos on the PCA9685 at 0x40. 27 drivers: the coils,
/ the start and launch buttons' lights (40, 41), the backbox LED (42) and an RGB output (45-47). Flipper
/ buttons: lower left 14 (main 48, hold 49), lower right 10 (66, 68), upper right 9 (58, 60); no EOS
/ switches. NC switches: the optos 24, 30, 33, 34, 51, 52 (trough 1) and 60. At rest the trough's four
/ balls are on 52-55. Its 84 RGB LEDs (config/alice.yaml PRLEDs, all polarity False) take 255 for off:
/ in a game the GI's outputs read 0 and the unlit inserts' 255. Start 15, launch 11, coin 0, tilt 13; the
/ service buttons exit 7, down 6, up 5, enter 4. Its servos: 1 Frank's riser, 2 the lab's lock arm, 15 the
/ guillotine.
/ Its topper is a board on a USB serial line of its own, which the game looks for as it starts and tells in commands of
/ three letters what to show: mech 20 its lights, 21 the brain, 22 the wiper, 23 the commands so far (the values:
/ proc_pinmame_topper, proc_public.h). The single LEDs are its own firmware's, which is not in the update
/ The set: the maker's update 1.1.0.5 (ac-gamecode.pkg, decrypted with the key the user gives VPMU's ROM
/ builder) as game/code, and the players of the system the set is built on: on Windows the Unity
/ 2019.3.0b10 Windows player for its display (game/code/uptest) as player/windows and Python 2.7 with the
/ game's packages as player/windows/python; on Linux the update's own Linux player runs the display and
/ VPMU's Python 2.7 with the packages is player/linux/python. The game reaches its display on
/ 127.0.0.1:9999; the display's window is 1368x768
/-------------------------------------------------------------------*/
PROC_INIT_LCD(acnc, proc_lcd1368, 3, FLIP_SW(FLIP_L | FLIP_UR) | FLIP_SOL(FLIP_L | FLIP_UR),
  0, "VPMU_PROC_STANDINS=topper ACGame:run_proc_game:ACGame", "uptest", 9999, 1368, 768, "",
  { { 14, 10, -1, -1, -1, 9, -1, -1 }, { 48, 49, 66, 68, -1, -1, 58, 60 }, 0, 15, 11, 13, { 7, 6, 5, 4 } },
  { 24, 30, 33, 34, 51, 52, 60, -1 }, { 1, 2, 3, -1 }, 1, 0x40, NULL, NULL, NULL, NULL, NULL, "2019.3.0b10")
ROM_START(acnc_1105)
  ROM_REGION(0x00017000, REGION_USER1, 0)
    ROM_LOAD("game/code/config/game_default_data.yaml", 0x00000000, 0x00000ad2, CRC(8703f8cc) SHA1(c3b290330b5baf7810405ccb514a1cdb5235cf0e))
    ROM_LOAD("game/code/ACGame.py", 0x00001000, 0x00001b22, CRC(1adb445c) SHA1(f33a02a3d5d6bdb34cd9f62eb7463809662ecd0e))
    ROM_LOAD("game/code/mainFunctions.pyc", 0x00003000, 0x00008665, CRC(bbcf3055) SHA1(deaf822b340c5117cb88f81e9aa02eba533dadbc))
    ROM_LOAD("game/code/uptest/main.x86_64", 0x0000c000, 0x00001880, CRC(ec1406a3) SHA1(ec3ab96ef49178d93f0d589b8f71117609cd318d))
    ROM_LOAD("game/code/uptest/main_Data/Managed/Assembly-CSharp.dll", 0x0000e000, 0x00008a00, CRC(cda0ad54) SHA1(bc7e1823e01c8f2d98c8824841d7194fc84dbbb8))
ROM_END
CORE_GAMEDEF(acnc, 1105, "Alice Cooper's Nightmare Castle (1.1.0.5)", 2018, "Spooky Pinball", proc_1368, 0)

/*-------------------------------------------------------------------
/ Houdini (American Pinball, 2017)
/ A P3-ROC with two PD-16s (board 5: drivers 32-39 and 48-55; board 6: 40-47 and 56-63) and three PD-LED
/ boards (addresses 2-4, 84 RGB LEDs in all, config/houdini.yaml PRLEDs, all polarity False: 255 is off);
/ servos on the PCA9685 at 0x40, channels 0 and 1 (the stage's), written as write_data(7, ...). Flipper
/ buttons: lower left 64 (main 37, hold 38), lower right 65 (35, 36); no EOS switches (14 and 58 unused).
/ 18 NC switches (optos): 16-19 (ramp, wire ramp exit, back of stage, stage), 32-34 (the right lock),
/ 35-38 (magic shop, front of stage, stage exit, trunk), 48-53 (the trough's six balls, trough2-7) and
/ 54 (the trough's jam, trough1). At rest the trough's six balls are on 48-53. Start 66, coin 74, tilt 71,
/ no launch button (the autoFire coil 32 plunges); the service buttons exit 68, down 69, up 70, enter 67.
/ The direct drivers C1-C5 (PDB numbering: drivers 1-5) are solenoids 51-55: 51 the start button's light
/ (driver 1 is also the placeholder lamp `temp` L1), 52 the shaker motor, 54 the backglass, 55 the knocker.
/ Its marquee is display 1, below the score display on PinMAME's screen (machine driver proc2).
/ The set: the maker's update 21.10.25 (houdini-gamecode_21.10.25.pkg, decrypted with the key the user
/ gives VPMU's ROM builder, or the maker's .zip of it) as game/houdini, the cabinet's /game/houdini, and
/ Python 2.7 with the game's packages as player/windows/python. The game starts as its cabinet's start-up
/ ends: houdini.run_proc_game(houdini.houdiniGame) (houdini.py's __main__ is the cabinet's updater). It
/ draws its score display (1366x768) and the marquee (640x480) itself, with PySDL2. It reads the
/ cabinet's own settings, ../local_config/config.yaml, before the update's config.yaml (a desktop's:
/ procgame's stand-in board, OSC switches, a keyboard): the first boot makes it from that one with the
/ real board, no OSC listener (UDP 9000) and no keyboard
/-------------------------------------------------------------------*/
static const int houdini_cust[] = { 1, 2, 3, 4, 5, -1 };
PROC_INIT2(houdini, 3, FLIP_SW(FLIP_L) | FLIP_SOL(FLIP_L),
  0, "houdini:run_proc_game:houdiniGame", NULL, 0, 1366, 768, "local_config",
  { { 64, 65, -1, -1, -1, -1, -1, -1 }, { 37, 38, 35, 36, -1, -1, -1, -1 }, 74, 66, -1, 71, { 68, 69, 70, 67 } },
  { 16, 17, 18, 19, 32, 33, 34, 35, 36, 37, 38, 48, 49, 50, 51, 52, 53, 54, -1 }, { 2, 3, 4, -1 }, 1, 0x40,
  "houdini", "1366x768 640x480",
  "local_config/config.yaml=config.yaml;pinproc_class=;default_modes.osc_input=false;keyboard_switch_map=",
  houdini_cust)
ROM_START(houdini_211025)
  ROM_REGION(0x0002d000, REGION_USER1, 0)
    ROM_LOAD("game/houdini/config/houdini.yaml", 0x00000000, 0x0000737a, CRC(6544c612) SHA1(cabbb0e8fb7e1d8e40166839d77068b5456a4795))
    ROM_LOAD("game/houdini/config.yaml", 0x00008000, 0x00000946, CRC(40a5a929) SHA1(413c28c2b44e1eb9c98d2759140b09b2879ad636))
    ROM_LOAD("game/houdini/houdini.py", 0x00009000, 0x00000abd, CRC(09960a6c) SHA1(18c94bd3b7544353074b69468905b5c2c1560d83))
    ROM_LOAD("game/houdini/houdini_main.pyc", 0x0000a000, 0x0001408a, CRC(178acc7f) SHA1(df228ddf4f4e6c09eb58499818ae3575fe872652))
    ROM_LOAD("game/houdini/procgame/game/skeletongame.pyc", 0x0001f000, 0x0000df60, CRC(75322ba8) SHA1(f2c0ce17a1906ef892c65afa39d712e9ce5390f2))
ROM_END
CORE_GAMEDEF(houdini, 211025, "Houdini (21.10.25)", 2017, "American Pinball", proc2, 0)

/*-------------------------------------------------------------------
/ Oktoberfest (American Pinball, 2018)
/ A P3-ROC with two PD-16s (board 6: drivers 32-39 and 56-63; board 7: 40-47 and 64-71; 48-55 are none's) and 21
/ PCA9685 LED boards on its I2C bus (0x40-0x54, 0x70 their all-call address): 103 RGB LEDs (config/oktoberfest.yaml
/ APLEDs), which the game writes with write_i2c_data(device << 9 | register, byte), as Hot Wheels'. They are lamps
/ 1-336: an LED's A0x<chip>-R<r>-G<g>-B<b> is lamps 16 (chip - 0x40) + r + 1, + g + 1 and + b + 1 (red, green, blue).
/ Its placeholder lamps L1 and L2 are drivers 1 and 2, which are coils. Solenoids 1-32 are drivers 32-63: 1 and 2 the
/ lower left flipper's main and hold, 3 left sling, 4 the OKTOBER magnet, 5 and 6 the ramp's lower and hold, 9 and 10
/ the upper right flipper's, 11 the flipper magnet, 12-14 the bottom, right and left pops, 15 the lane magnet, 25 the
/ trough kicker, 26 autoFire, 27 and 28 the lower right flipper's, 29 right sling, 30 the FEST magnet; 51-58 are
/ drivers 64-71: 51 scoop, 52 barrel release, 53 upper sling, 54 drop target, 55 its trip, 56 VUK, 57 coaster
/ release; and 59-63 the direct drivers C1-C4 and C7: 59 the start button's light, 60 the backglass, 61 the shaker,
/ 62 the cabinet's GI, 63 the knocker.
/ Flipper buttons: lower left 0, lower right 1, upper right 2; EOS left 83, right 56. The upper right flipper has no EOS
/ switch, and PinMAME's core is told so (no FLIP_EOS): it would make its own in the flipper column, which is switch 92
/ here, the PROST targets' R, on each flip. 18 NC switches (optos): 32-36
/ (the ramps, the left orbit), 38 (the bartender's subway), 48-54 (the trough's six, trough1-6, and its jam, trough7),
/ 64 and 65 (the bar's door open and closed), 66 (the bartender's home), 67 and 69 (the orbits' exits). At rest the six
/ balls are on 48-53 and the coin door shut (9): with it open the game serves no ball. Start 8, coin 10 (coin1), tilt
/ 7; the launch key is the Mag Nab button, 15 (the plunger is a mechanical one); the service buttons exit 4, down 5,
/ up 6, enter 3.
/ C8-C15 are its two stepper motors' lines, with a pulse for each step (a patter). The bar's door, mech 16 (step C9,
/ direction C8, on toward open): 0 closed, 50 open, the game's own positions; its switches 65 and 64 are made at
/ either end, where the board's rules stop it. The bartender, Otto, mech 17 (step C13, direction C12, on clockwise):
/ he turns round, 400 steps a turn (the game's positions are two steps each), his home (switch 66) at 0. Their
/ drivers' sleep lines (C10, C11) are left out, as Galactic Tank Force's, and the game never drives C14 and C15.
/ The set: the maker's update 22.09.19 (okto-gamecode_22.09.19.pkg, decrypted with the key the user gives VPMU's ROM
/ builder, or the maker's .zip of it) as game, the cabinet's /game: the game is in oktoberfest and imports procgame
/ and ApiLib from /game (VPMU_PROC_IMPORT). It starts as its oktoberfest.py does: run_proc_game(OktoberfestGame,
/ .005). It draws its 1366x768 screen itself, with PySDL2, and plays its own sound. The game reads the cabinet's own
/ settings, ../local_config/config.yaml, before the update's config.yaml: the first boot makes it from that one, with
/ no OSC listener (UDP 9000) and no keyboard, as Houdini's
/-------------------------------------------------------------------*/
static const int okto_cust[] = { 64, 65, 66, 67, 68, 69, 70, 71, 1, 2, 3, 4, 7, -1 };
static const int okto_leds[] = { 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d,
  0x4e, 0x4f, 0x50, 0x51, 0x52, 0x53, 0x54, -1 };
static const proc_tStepper okto_steppers[] = {
  { -1, 9, 8, 1, -1, { -1, -1, -1 }, 0, 50, 0, { { 65, -PROC_FAR, 3 }, { 64, 47, PROC_FAR }, { -1 } } },
  { -1, 13, 12, 1, -1, { -1, -1, -1 }, 0, 400, 0, { { 66, -PROC_FAR, 2 }, { 66, 398, PROC_FAR }, { -1 } }, 1 },
  { 0 }
};
PROC_INIT_LEDS(okto, 21, FLIP_SW(FLIP_L | FLIP_UR) | (FLIP_SOL(FLIP_L | FLIP_UR) & ~FLIP_EOS(FLIP_UR)),
  0, "VPMU_PROC_IMPORT=. procgame.game.skeletongame:run_proc_game:oktoberfest_main.OktoberfestGame:0.005",
  NULL, 0, 1366, 768, "local_config",
  { { 0, 1, 83, 56, -1, 2, -1, -1 }, { 32, 33, 58, 59, -1, -1, 40, 41 }, 10, 8, 15, 7, { 4, 5, 6, 3 } },
  { 32, 33, 34, 35, 36, 38, 48, 49, 50, 51, 52, 53, 54, 64, 65, 66, 67, 69, -1 }, { -1 }, 0, -1,
  "oktoberfest", "1366x768",
  "local_config/config.yaml=config.yaml;default_modes.osc_input=false;keyboard_switch_map=",
  okto_cust, okto_leds, NULL, NULL, okto_steppers)
ROM_START(okto_220919)
  ROM_REGION(0x00037000, REGION_USER1, 0)
    ROM_LOAD("game/oktoberfest/config/oktoberfest.yaml", 0x00000000, 0x0000b9a9, CRC(46a045f6) SHA1(c7bb924a5cdba6d00bdd8315ada2a98db665f085))
    ROM_LOAD("game/oktoberfest/config/version.txt", 0x0000c000, 0x00000009, CRC(9dfa046f) SHA1(557f413f3768930ee23ee9f9cee72cc95f25c924))
    ROM_LOAD("game/oktoberfest/config.yaml", 0x0000d000, 0x00000a5f, CRC(0bdc3088) SHA1(468f7fa8fbff7d9eafa305dcd137da7763a57068))
    ROM_LOAD("game/oktoberfest/oktoberfest.py", 0x0000e000, 0x00000102, CRC(75b240d7) SHA1(64c2a59a01c202c3e02e105c2f2ee7e39f8a67fb))
    ROM_LOAD("game/oktoberfest/oktoberfest_main.pyc", 0x0000f000, 0x00009ca4, CRC(05fd267f) SHA1(7af2bb2b572ed8e6567ee0514180b20725a16628))
    ROM_LOAD("game/oktoberfest/steppers.pyc", 0x00019000, 0x00005df3, CRC(3432a9ec) SHA1(65d6af6c506ec9a44db5def155a7c19e7a715235))
    ROM_LOAD("game/ApiLib/apiGame.pyc", 0x0001f000, 0x00008d6e, CRC(60a6f058) SHA1(0809ce154e12baed145fface64b29edf4f2c2401))
    ROM_LOAD("game/procgame/game/skeletongame.pyc", 0x00028000, 0x0000ec1c, CRC(9e4afa74) SHA1(a33c52fed5b7c252925792601ba13d7d77371138))
ROM_END
CORE_GAMEDEF(okto, 220919, "Oktoberfest (22.09.19)", 2018, "American Pinball", proc, 0)

/*-------------------------------------------------------------------
/ Hot Wheels (American Pinball, 2021)
/ A P3-ROC with one PD-16 (board 5: drivers 32-39 and 48-55) and 31 PCA9685 LED boards on its I2C bus
/ (0x40-0x5D and 0x72; 0x70 is their all-call address): 154 RGB LEDs (config/hotWheels.yaml APLEDs), which
/ the game writes with write_i2c_data(device << 9 | register, byte). They are lamps 1-496: an LED's
/ A0x<chip>-R<r>-G<g>-B<b> (chips 0x40-0x5D) is lamps 16 (chip - 0x40) + r + 1, + g + 1 and + b + 1 (red,
/ green, blue), and chip 0x72's channel c lamp 481 + c: the four flashers 0-3, the backpanel's red, green and
/ blue 7-9, the spinning car 11.
/ Flipper buttons: lower left 0 (main 32,
/ hold 33), lower right 1 (50, 51); EOS left 64, right 40. 16 NC switches (optos): 16-23 (the inline drops,
/ the drop target, the ramps' and the left orbit's exits), 27 (return ramp exit) and 72-78 (the trough's seven,
/ trough1-7). At rest the six balls are on 72-77 (trough1-6; 78 is the jam spot behind trough1, the eject end),
/ the coin door shut (9). Start 8,
/ coin 10 (coin1), tilt 7, no launch button (the autoFire coil 49 plunges; the trough kicker is 48); the
/ service buttons exit 4, down 5, up 6, enter 3. The direct drivers C1-C15 (PDB numbering: drivers 1-15) are
/ solenoids 51-65: 51 the start button's light, 52 the backglass, 53 the shaker, 55 the spinning car, 59 the
/ knocker, 62 the big kicker, 63-65 the pops (C0 is not a driver the P-ROC drives).
/ The set: the maker's update 21.10.24 (hotwheels-gamecode_21.10.24.pkg, decrypted with the key the user
/ gives VPMU's ROM builder, or the maker's .zip of it) as game/hw, the cabinet's /game/hw: the game is in
/ hw/hotWheels. It starts as the cabinet's launcher.py does, with its display program reached at
/ 127.0.0.1:16726 (USING_AVCONTROLLER): run_proc_game(HotWheelsGame, .005). The display program on the
/ cabinet is a Linux program of the maker's; VPMU's own stands in for it on that port and draws the 1366x768
/ screen from the game's assets (src/proc/av) into its frames, PinMAME's screen. The game reads the
/ cabinet's own settings, ../local_config/config.yaml, made at the first boot: no desktop, none of
/ procgame's own display modes (the display program shows it), no OSC listener
/-------------------------------------------------------------------*/
static const int hotwheels_cust[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, -1 };
static const int hotwheels_leds[] = { 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4c,
  0x4d, 0x4e, 0x4f, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x72, -1 };
PROC_INIT_LEDS(hotwheels, 31, FLIP_SW(FLIP_L) | FLIP_SOL(FLIP_L),
  0, "USING_AVCONTROLLER=1 procgame.game.skeletongame:run_proc_game:hotWheels_main.HotWheelsGame:0.005", NULL, 16726, 1366, 768,
  "local_config hw/local_config",
  { { 0, 1, 64, 40, -1, -1, -1, -1 }, { 32, 33, 50, 51, -1, -1, -1, -1 }, 10, 8, -1, 7, { 4, 5, 6, 3 } },
  { 16, 17, 18, 19, 20, 21, 22, 23, 27, 72, 73, 74, 75, 76, 77, 78, -1 }, { -1 }, 0, -1,
  "hw/hotWheels", "1366x768",
  "hw/local_config/config.yaml=;use_desktop=false;default_modes.dmd=false;default_modes.score_display=false;"
  "default_modes.bonus_tally=false;default_modes.attract=false;default_modes.osc_input=false;default_modes.service_mode=false",
  hotwheels_cust, hotwheels_leds)
ROM_START(hotwheels_211024)
  ROM_REGION(0x00022000, REGION_USER1, 0)
    ROM_LOAD("game/hw/hotWheels/config/hotWheels.yaml", 0x00000000, 0x00008e9b, CRC(743bea11) SHA1(6a032361da66eb7194d6f5caa05a007b17ca8767))
    ROM_LOAD("game/hw/hotWheels/hotWheels_main.pyc", 0x00009000, 0x000076bb, CRC(1d1b9084) SHA1(1509688ffdd8b50598a38d69c12ce3c3beed7551))
    ROM_LOAD("game/hw/hotWheels/launcher.py", 0x00011000, 0x00000179, CRC(77327a85) SHA1(8e5a826d4dea8f2f9b5262b63ab1e561666ee76d))
    ROM_LOAD("game/hw/hotWheels/procgame/game/skeletongame.pyc", 0x00012000, 0x0000e19c, CRC(2532c45a) SHA1(91910e818bed341e867c669015f276b61fc3f95c))
    ROM_LOAD("game/hw/launcher.py", 0x00021000, 0x00000124, CRC(5bf50ec4) SHA1(fdefe286a73e4eb9d885dbf665fc5a4286bdd854))
ROM_END
CORE_GAMEDEF(hotwheels, 211024, "Hot Wheels (21.10.24)", 2021, "American Pinball", proc_snd, 0)

/*-------------------------------------------------------------------
/ Legends of Valhalla (American Pinball, 2021)
/ A P3-ROC with one PD-16 (board 6: drivers 32-47) and 21 PCA9685 LED boards on its I2C bus (0x40-0x45, 0x49, 0x4A,
/ 0x4E-0x52, 0x54-0x5A and 0x72; 0x70 is their all-call address): 103 LEDs (config/machine.yaml APLEDs), which the
/ game writes with write_i2c_data(device << 9 | register, byte), as Hot Wheels'. They are lamps 1-448: an RGB LED's
/ A0x<chip>-R<r>-G<g>-B<b> is lamps 16 (chip - 0x40) + r + 1, + g + 1 and + b + 1 (red, green, blue; the numbers of the
/ addresses without a board stay dark), and chip 0x72's channel c, a flasher or spot of one colour, lamp 433 + c. The
/ seven rows of address 0xA3 are lights the maker took out. Its placeholder lamp L11 is driver 11, which is no coil.
/ Solenoids 1-16 are drivers 32-47: 1 the trough kicker, 2 and 3 the lower left flipper's main and hold, 4 left sling, 5
/ scoop, 6 and 7 the upper left flipper's, 8 the hammer's magnet, 9 autoPlunger, 10 and 11 the lower right flipper's, 12
/ right sling, 13 the Berzerker drop target, 14 its trip, 15 the ship's magnet, 16 the ship's post; 51-56 are the
/ direct drivers C1-C3, C9, C12 and C13: 51 the start button's light, 52 the backbox, 53 the shaker, 54 the knocker, 55
/ Thor's hammer, 56 its hold.
/ Flipper buttons: lower left 0, lower right 1, upper left 15; EOS left 25, right 24, none for the upper one (PinMAME's
/ core is told so, as for Oktoberfest). 14 NC switches (optos): 40, 43 and 44 (the ramps' entries), 41 scoop, 42 subway,
/ 45 and 46 (the ship's locks; the third ball in it rests on 44 and keeps it on, which starts the ship's multiball),
/ 48-54 (the trough's six, trough1-6, and its eject). At rest the six balls are on 48-53. Start 8, coin 10 (coin1),
/ tilt 7, coin door 9; the launch key is the Action Button, 2 (the plunger is a mechanical one); the service buttons
/ exit 4, down 5, up 6, enter 3.
/ The set: the maker's update 25.08.27 (lov-gamecode_25.08.27.pkg, decrypted with the key the user gives VPMU's ROM
/ builder, or the maker's .zip of it) as game/legends, the cabinet's /game/legends. It starts as its launcher.py does:
/ run_proc_game(LegendsGame, .002). It draws its 1366x768 screen itself, with PySDL2, and plays its own sound. The
/ update has no settings file of the cabinet's, ../local_config/config.yaml: the first boot makes it, with the folders
/ the update has, the screen's size and rate, no OSC listener (UDP 9000), and none of procgame's own attract mode,
/ which would take the place of the game's
/-------------------------------------------------------------------*/
static const int lov_cust[] = { 1, 2, 3, 9, 12, 13, -1 };
static const int lov_leds[] = { 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d,
  0x4e, 0x4f, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x72, -1 };
PROC_INIT_LEDS(lov, 28, FLIP_SW(FLIP_L | FLIP_UL) | (FLIP_SOL(FLIP_L | FLIP_UL) & ~FLIP_EOS(FLIP_UL)),
  0, "USING_AVCONTROLLER=0 procgame.game.skeletongame:run_proc_game:legend_main.LegendsGame:0.002",
  NULL, 0, 1366, 768, "local_config",
  { { 0, 1, 25, 24, 15, -1, -1, -1 }, { 33, 34, 41, 42, 37, 38, -1, -1 }, 10, 8, 2, 7, { 4, 5, 6, 3 } },
  { 40, 41, 42, 43, 44, 45, 46, 48, 49, 50, 51, 52, 53, 54, -1 }, { -1 }, 0, -1,
  "legends", "1366x768",
  "local_config/config.yaml=;config_path=./config;use_virtual_dmd_only=true;dmd_grid_path=./assets/dmd/;"
  "hdfont_dir=./assets/dmd/fonts/;sfx_dir=sfx/;dmd_dots_w=1366;dmd_dots_h=768;dmd_framerate=30;desktop_dmd_scale=1;"
  "default_modes.osc_input=false;default_modes.attract=false",
  lov_cust, lov_leds)
ROM_START(lov_250827)
  ROM_REGION(0x00030000, REGION_USER1, 0)
    ROM_LOAD("game/legends/config/machine.yaml", 0x00000000, 0x00006434, CRC(afcb09bf) SHA1(2bb620e9c2943dcc1f0ce7aa058f70b0e823155c))
    ROM_LOAD("game/legends/config/version.txt", 0x00007000, 0x0000000a, CRC(17102a11) SHA1(aa7da18f9ed09d641a0e4ee717de47ca7365c558))
    ROM_LOAD("game/legends/launcher.py", 0x00008000, 0x0000018d, CRC(88c28b14) SHA1(dbb242b8a04454a578a54419d892e936d6920975))
    ROM_LOAD("game/legends/legend_main.pyc", 0x00009000, 0x00009e64, CRC(066a98bc) SHA1(40d6db1b77d49ff3839243f4a8647f22048f5f4d))
    ROM_LOAD("game/legends/my_modes/Axe.pyc", 0x00013000, 0x000062e5, CRC(4aeaacd6) SHA1(0f89cde30f8bd98a96a867e47ba22aa8a4bbc9cc))
    ROM_LOAD("game/legends/attractLegend.pyc", 0x0001a000, 0x0000136a, CRC(55f932c2) SHA1(b736ef40b26a662efbc3a3ba4facd5b4b4cb438a))
    ROM_LOAD("game/legends/procgame/game/skeletongame.pyc", 0x0001f000, 0x0000df8f, CRC(747916b9) SHA1(e249cc523bb02debf579e183bce545eb56ae264a))
ROM_END
CORE_GAMEDEF(lov, 250827, "Legends of Valhalla (25.08.27)", 2021, "American Pinball", proc, 0)

/*-------------------------------------------------------------------
/ Galactic Tank Force (American Pinball, 2023)
/ A P3-ROC with one PD-16 (board 4: drivers 32-47) and 44 PCA9685 LED boards on its I2C bus (0x40-0x42,
/ 0x44-0x53, 0x55-0x66, 0x68-0x6A, 0x6C-0x6E and 0x72): 226 LEDs (config/tank.yaml APLEDs), which the game
/ writes with write_i2c_data(device << 9 | register, byte), as Hot Wheels'. They are lamps 1-704: an LED's
/ A<chip>-R<r>-G<g>-B<b> is lamps 16 j + r + 1, + g + 1 and + b + 1 (red, green, blue), j the chip's place in
/ that list (0x40 is 0, 0x72 is 43). Its placeholder lamps L1 and L2 are drivers 1 and 2, which are coils.
/ Flipper buttons: lower left 0 (main 34, hold 35), lower right 1 (47, 46); EOS left 67, right 70. 22 NC
/ switches: 63, 72-78 (the trough's seven, trough1-7), 83-86 (the ramp's), 87-89 (the lock's) and the spares
/ 90-96. At rest the six balls are on 72-77, the coin door shut (9). Start 8, coin 10 (coin1), tilt 7, no
/ launch button (the autoFire coil 39 plunges; the trough kicker is 38); the service buttons exit 4, down 5,
/ up 6, enter 3. The direct drivers C1-C15 (PDB numbering: drivers 1-15) are solenoids 51-65: 51 the start
/ button's light, 52 the backglass, 53 the shaker, 54 the tank topper, 57 the beacon, 59 the knocker, 62 the
/ lock magnet, 63 and 64 the right and left VUKs, 65 the lock release. C16-C21 drive the two stepper motors,
/ with a pulse for each step (a patter): the robot in the tank, mech 16 (step C17, direction C16, on up),
/ which rises from its home (switch 82, made at rest) to the top (switch 81, the game's position 293), and the
/ saucer's crank, mech 17 (step C21, direction C20), which turns round, its home (switch 80) at 0. Each is
/ where it is in steps (the game's positions are two steps each). Their drivers' sleep lines (C18, C19) are
/ left out: the game wakes a motor before it steps it.
/ The set: the maker's update 26.07.27B (tank-gamecode_26.07.27B.pkg, decrypted with the key the user gives
/ VPMU's ROM builder, or the maker's .zip of it) as game, the cabinet's /game: the game is in tank and imports
/ procgame and ApiLib from /game (VPMU_PROC_IMPORT). It runs on Python 3.14, as the cabinet's does (its .pyc
/ are 3.14's), and starts as the cabinet's launcher.py does, in /game/tank, with its display program reached
/ at 127.0.0.1:16726 (USING_AVCONTROLLER): run_proc_game(TankGame, .002). VPMU's display program stands in for
/ the maker's (its 1.7.1: the lines of a text aligned as the text is) and draws its 1920x1080 screen from the
/ game's assets (src/proc/av). The game reads the
/ cabinet's own settings, ../local_config/config.yaml, made at the first boot: no desktop, none of procgame's
/ own display or service modes, no OSC listener
/-------------------------------------------------------------------*/
static const int tank_cust[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, -1 };
static const int tank_leds[] = { 0x40, 0x41, 0x42, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d, 0x4e,
  0x4f, 0x50, 0x51, 0x52, 0x53, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f, 0x60, 0x61, 0x62,
  0x63, 0x64, 0x65, 0x66, 0x68, 0x69, 0x6a, 0x6c, 0x6d, 0x6e, 0x72, -1 };
static const proc_tStepper tank_steppers[] = {
  { -1, 17, 16, 1, -1, { -1, -1, -1 }, 0, 590, 0, { { 82, -PROC_FAR, 3 }, { 81, 585, PROC_FAR }, { -1 } } },
  { -1, 21, 20, 1, -1, { -1, -1, -1 }, 0, 400, 0, { { 80, -PROC_FAR, 2 }, { 80, 398, PROC_FAR }, { -1 } }, 1 },
  { 0 }
};
PROC_INIT_LEDS_LCD(tank, proc_lcd1080, 44, FLIP_SW(FLIP_L) | FLIP_SOL(FLIP_L),
  0, "USING_AVCONTROLLER=1 VPMU_PROC_IMPORT=. procgame.game.skeletongame:run_proc_game:tank.tank_main.TankGame:0.002",
  NULL, 16726, 1920, 1080, "local_config",
  { { 0, 1, 67, 70, -1, -1, -1, -1 }, { 34, 35, 47, 46, -1, -1, -1, -1 }, 10, 8, -1, 7, { 4, 5, 6, 3 } },
  { 63, 72, 73, 74, 75, 76, 77, 78, 83, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 95, 96, -1 }, { -1 }, 0, -1,
  "tank", "1920x1080",
  "local_config/config.yaml=;use_desktop=false;default_modes.dmd=false;default_modes.osc_input=false;"
  "default_modes.service_mode=false",
  tank_cust, tank_leds, NULL, NULL, tank_steppers, 0, 0, 0, "3.14", "1.7.1")
ROM_START(tank_260727b)
  ROM_REGION(0x00029000, REGION_USER1, 0)
    ROM_LOAD("game/tank/config/tank.yaml", 0x00000000, 0x0000cf45, CRC(a733bcec) SHA1(e1f32bdc97a8715f5cdc7ceb61f6f3f941002e2e))
    ROM_LOAD("game/tank/config/version.txt", 0x0000d000, 0x00000009, CRC(4242ee81) SHA1(8030f37822f08a1abe63691cd5a77f4d3ad78bbc))
    ROM_LOAD("game/tank/tank_main.py", 0x0000e000, 0x0000880e, CRC(2847c05f) SHA1(5770308facd8c6f3607f837341dad56d1044f44b))
    ROM_LOAD("game/launcher.py", 0x00017000, 0x0000016b, CRC(d5ee8cd7) SHA1(efce754ce009fb27b90a1da790663300f588aa82))
    ROM_LOAD("game/procgame/game/skeletongame.py", 0x00018000, 0x00010f9a, CRC(cd11d071) SHA1(cf520b615d85d48604b52fbcfd2a94a95efffc1b))
ROM_END
CORE_GAMEDEF(tank, 260727b, "Galactic Tank Force (26.07.27B)", 2023, "American Pinball", proc_1080, 0)

/*-------------------------------------------------------------------
/ Barry O's BBQ Challenge (American Pinball, 2024)
/ A P3-ROC with one PD-16 (board 4: drivers 32-47) and 43 PCA9685 LED boards on its I2C bus (0x40-0x42, 0x44, 0x46,
/ 0x48, 0x4A, 0x4C-0x52, 0x55-0x59, 0x5B-0x5F, 0x61, 0x62, 0x64, 0x65, 0x68, 0x69, 0x6C-0x6F, 0x72, 0x74-0x76, 0x78,
/ 0x79 and 0x7C-0x7E): 193 LEDs (config/bbq.yaml APLEDs), which the game writes with write_i2c_data(device << 9 |
/ register, byte), as Galactic Tank Force's. They are lamps 1-688: an LED's A<chip>-R<r>-G<g>-B<b> is lamps
/ 16 j + r + 1, + g + 1 and + b + 1 (red, green, blue), j the chip's place in that list (0x40 is 0, 0x7E is 42); one of
/ one colour, A<chip>-R<r>, is lamp 16 j + r + 1.
/ Solenoids 1-16 are drivers 32-47: 1 right sling, 2 left sling, 3 and 4 the left flipper's main and hold, 5 and 6 the
/ right one's hold and main, 7 trough kicker, 8 autoFire (it plunges), 12 left pop, 13 bottom pop, 14 right pop, 15 the
/ drop targets' reset, 16 right saucer; 9-11 are not used. 51-59 are the direct drivers C1-C4, C9 and C12-C15 (PDB
/ numbering: drivers 1-15): 51 the start button's light, 52 the backglass, 53 the shaker, 54 the cabinet's GI, 55 the
/ knocker, 56 top saucer, 57 and 58 the left and right gates, 59 left saucer. It has no motors.
/ Flipper buttons: left 0, right 1; EOS left 67, right 68. 12 NC switches: 24, 25 and 31 (the drop targets), 72-77 (the
/ trough's six, trough1-6), 78 (its jam opto), 81 and 83 (the ramps'). At rest the six balls are on 72-77, the coin door
/ shut (9). Start 8, coin 10 (coin1), tilt 7, no launch button; the service buttons exit 4, down 5, up 6, enter 3.
/ The set: the maker's update 24.07.04 (bbq-gamecode_24.07.04.pkg, decrypted with the key the user gives VPMU's ROM
/ builder, or the maker's .zip of it) as game, the cabinet's /game: the game is in bbq and imports procgame, ApiLib
/ and its own package bbq from /game (VPMU_PROC_IMPORT). It is made for Python 3.12 and comes with its sources, which
/ VPMU's Python 3.14 runs. It starts in /game/bbq, with its display program reached at 127.0.0.1:16726
/ (USING_AVCONTROLLER): run_proc_game(BbqGame, .005). That is the maker's own, apiav 1.6B, under VPMU's ELF host on
/ Windows; elsewhere, or when it does not run, VPMU's display stands in for it and draws both screens from the game's
/ assets (src/proc/av): the main one, 1920x1080, and the small one in the playfield (hud), 800x480, PinMAME's second
/ display. The game reads the cabinet's own settings, ../local_config/config.yaml,
/ made at the first boot: no desktop, none of procgame's own display or service modes, no OSC listener
/-------------------------------------------------------------------*/
static const int bbq_cust[] = { 1, 2, 3, 4, 9, 12, 13, 14, 15, -1 };
static const int bbq_leds[] = { 0x40, 0x41, 0x42, 0x44, 0x46, 0x48, 0x4a, 0x4c, 0x4d, 0x4e, 0x4f, 0x50, 0x51, 0x52,
  0x55, 0x56, 0x57, 0x58, 0x59, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f, 0x61, 0x62, 0x64, 0x65, 0x68, 0x69, 0x6c, 0x6d, 0x6e,
  0x6f, 0x72, 0x74, 0x75, 0x76, 0x78, 0x79, 0x7c, 0x7d, 0x7e, -1 };
PROC_INIT_LEDS_LCD(bbq, proc_lcd1080_2, 43, FLIP_SW(FLIP_L) | FLIP_SOL(FLIP_L),
  0, "USING_AVCONTROLLER=1 VPMU_PROC_IMPORT=. procgame.game.skeletongame:run_proc_game:bbq.bbq_main.BbqGame:0.005",
  NULL, 16726, 1920, 1080, "local_config",
  { { 0, 1, 67, 68, -1, -1, -1, -1 }, { 34, 35, 37, 36, -1, -1, -1, -1 }, 10, 8, -1, 7, { 4, 5, 6, 3 } },
  { 24, 25, 31, 72, 73, 74, 75, 76, 77, 78, 81, 83, -1 }, { -1 }, 0, -1,
  "bbq", "1920x1080 800x480",
  "local_config/config.yaml=;use_desktop=false;default_modes.dmd=false;default_modes.osc_input=false;"
  "default_modes.service_mode=false",
  bbq_cust, bbq_leds, NULL, NULL, NULL, 0, 0, 0, "3.14", "1.6B", "/apiav")
ROM_START(bbq_240704)
  ROM_REGION(0x00029000, REGION_USER1, 0)
    ROM_LOAD("game/bbq/config/bbq.yaml", 0x00000000, 0x0000ca30, CRC(ac04cb8b) SHA1(0aa254031559c0c2bf8bae257c5354398374a82b))
    ROM_LOAD("game/bbq/config/version.txt", 0x0000d000, 0x00000009, CRC(50c9a7f3) SHA1(52cf9ad0b4e84db04940f3da0d20a28cba28827a))
    ROM_LOAD("game/bbq/bbq_main.py", 0x0000e000, 0x00009720, CRC(01feb5fa) SHA1(6b0fa071361bb98947e3ebbb225f51760078245b))
    ROM_LOAD("game/launcher.py", 0x00017800, 0x00000274, CRC(61f3c01e) SHA1(c0149c981033f41a68f3744e2b05a186c1a9efa8))
    ROM_LOAD("game/procgame/game/skeletongame.py", 0x00018000, 0x00010f9a, CRC(cd11d071) SHA1(cf520b615d85d48604b52fbcfd2a94a95efffc1b))
ROM_END
CORE_GAMEDEF(bbq, 240704, "Barry O's BBQ Challenge (24.07.04)", 2024, "American Pinball", proc_1080_2, 0)

/*-------------------------------------------------------------------
/ Rick and Morty (Spooky Pinball, 2020)
/ A P3-ROC with two PD-16s (board 6: drivers 32-47; board 5: 48-63) and five PD-LED boards (addresses 0-4,
/ config/RM_PROTOTYPE1.yaml PRLEDs, all polarity False: 255 is off): an LED's A<board>-R<r>-G<g>-B<b> is lamps
/ 84 board + r + 1, + g + 1 and + b + 1, a digit's segment or a meter's light its R alone; no servos. Solenoids:
/ 1 right drops reset, 2 right drop down, 3 scoop, 4 ship post, 5 diverter, 6 topper motor, 7 and 8 topper
/ flashers, 10 portal eject flasher, 11 garage flasher, 12 left drop down, 13 left drops reset, 14 portal trough
/ eject, 15 pop, 16 left flipper, 17 trough eject, 18 autoplunger, 19 right flipper, 20 right sling, 21 antigravity
/ magnet, 22 upper right flipper, 23 knocker, 24 shaker, 25 and 26 the launch and start buttons' lights, 27 portal
/ flasher, 28 backbox LED, 29 flooble crank flasher, 30-32 the speaker lights' blue, green and red.
/ Flipper buttons: lower left 14 (driver 47), lower right 8 (50), upper right 10 (53), one coil each, held by
/ its patter; EOS left 58, right 57. 16 NC switches (optos): 16-23 (subway, garage, the ship's two on the left, its
/ gate, its two on the right, left ramp made) and 40-47 (house, the ramps, the portal trough's first and jam, the
/ trough's jam and trough1). At rest the trough's five balls are on 47 and 52-55 (trough1-5; 44, 60 and 59 are the
/ portal trough's). Start 15, coin 0 (coin1), tilt 13, launch 11, antigravity 9; the service buttons exit 7, down
/ 6, up 5, enter 4.
/ The set: the maker's update 2023.03.22 (rm-gamecode-20230322.pkg, decrypted with the key the user gives VPMU's ROM
/ builder) as game/RickAndMorty, the cabinet's /game/RickAndMorty. The game draws its 1280x720 screen itself, with
/ PySDL2, and plays its videos (H.264) with ffpyplayer in a process of its own: VPMU_PROC_PLAYER has proc_host.py
/ stand in for both with VPMU's decoder
/-------------------------------------------------------------------*/
PROC_INIT_LCD(rickmorty, proc_lcd720, 5, FLIP_SW(FLIP_L | FLIP_UR) | FLIP_SOL(FLIP_L | FLIP_UR),
  0, "VPMU_PROC_PLAYER=ffpyplayer RMGame:run_proc_game:RMGame", NULL, 0, 1280, 720, "",
  { { 14, 8, 58, 57, -1, 10, -1, -1 }, { 47, -1, 50, -1, -1, -1, 53, -1 }, 0, 15, 11, 13, { 7, 6, 5, 4 } },
  { 16, 17, 18, 19, 20, 21, 22, 23, 40, 41, 42, 43, 44, 45, 46, 47, -1 }, { 0, 1, 2, 3, 4, -1 }, 1, -1,
  "RickAndMorty", "1280x720")
ROM_START(rickmorty_230322)
  ROM_REGION(0x0003b000, REGION_USER1, 0)
    ROM_LOAD("game/RickAndMorty/config.yaml", 0x00000000, 0x00000c31, CRC(d054320e) SHA1(26684bfa64b5d10d201a64f386879d60beb106b1))
    ROM_LOAD("game/RickAndMorty/config/RM_PROTOTYPE1.yaml", 0x00001000, 0x0000c1f7, CRC(00bd7750) SHA1(78b0207d7962f72fd30a4bf1b49bbd2a65dddeb0))
    ROM_LOAD("game/RickAndMorty/RMGame.pyc", 0x0000e000, 0x0000aae1, CRC(fc9154b8) SHA1(9628a3f09e56d8934ad8b133147275b666b5f822))
    ROM_LOAD("game/RickAndMorty/my_modes/DimensionController.pyc", 0x00019000, 0x00012ca2, CRC(03eb5592) SHA1(8a010f6dcbdf5017cc164b8caa414cc4283d0a55))
    ROM_LOAD("game/RickAndMorty/procgame/game/skeletongame.pyc", 0x0002c000, 0x0000e2be, CRC(48acdcb2) SHA1(007a1f445c176ac675cdb3b28bf71716f13a4e11))
ROM_END
CORE_GAMEDEF(rickmorty, 230322, "Rick and Morty (2023.03.22)", 2020, "Spooky Pinball", proc_720, 0)

/*-------------------------------------------------------------------
/ The Big Lebowski (Dutch Pinball, 2019)
/ A P3-ROC on PDB boards (config/machine.yaml: machineType pdb): 80 switches (SD0-79) and 64 drivers (C0-C63, drivers
/ 0-63), two PD-LED boards (addresses 4 and 5, all polarity True: an LED's A<board>-N<n> or -R<r>-G<g>-B<b> is lamp
/ 84 (board - 4) + output + 1), no servos. Solenoids 1-32 are drivers 0-31: 1 right sling, 2 left sling, 3 kickback,
/ 4 left flipper, 5 autofire, 6 right flipper, 7 and 8 their holds, 9-14, 16, 23 and 24 the bowling pins (pin1-pin10),
/ 15 trough, 18 bowling return, 19 bowling release (20-32 the steppers' lines); solenoids 51-64 drivers 39-49 and
/ 61-63: 51 upper flipper hold, 52 its main, 53 shooter lane diverter, 54 VUK, 55 right jet, 56 right ball gate, 57
/ left ball gate, 58 left ramp diverter, 59 left jet, 60 saucer, 61 scoop, 62 knocker, 63 the mod driver, 64 topper.
/ Flipper buttons: lower left 67 (main 3, hold 6), lower right 65 (5, 7), upper right 64 (40, 39); no EOS switches.
/ The game reads a switch whose config has polarity True (all of SD0-63) inverted, and an NC one inverted again: the
/ board sees the 49 that are not NC (optos 0, 2-5, 12, 14, 33, 35, 37, 40-42, 49, 59) inverted. At rest the five balls
/ are on 14, 0, 3, 5 and 2 (trough1-5), the alley's ball on 29 and the coin door is shut (70). Start 68, launch 66,
/ coin 74 (credit1), tilt 69; the service buttons exit 72, down 78, up 77, enter 76.
/ Its three steppers (A, B, C: mechs 16-18): the bowling alley's ball release (A: aux port line 0, direction 19, enable
/ 20, mode 30, 31, 24; 885 units; 28 closed at either end, 27 over the right half), the car on the mini playfield (B: a
/ patter on driver 27, direction 25, enable 26, mode 28, 29, 32; 1637 units; the parking targets 21 and 22 at the
/ front, carClose 24 at the back) and the rug (C: aux port line 1, direction 33, enable 34, mode 36-38; 126200 units;
/ 38 at the front, 39 at the back). Its lines are inverted (a driver on is a line low): an enable driver on holds the
/ stepper; a step moves 1 << (5 - its mode lines on) of the game's units, the bowling alley and the car toward 0 while
/ their direction driver is on, the rug toward its back.
/ The game's aux program puts the steps of both on the port at once (one bowling step to 26 of the rug's a pass).
/ The set: the maker's update 1.15 (TBL-v1.15.zip, a PyInstaller program for the cabinet's Linux) as game/code with
/ the program's own modules taken out of it (its script start.py and dp, game, requests and their packages, Python
/ 2.7 bytecode), and in game/code/assets the assets its cabinet had: an update brings only those it changes, so the
/ builder adds a cabinet's own /game (its version folder's assets first, then the shared ones), and the update's own
/ win over both. It runs in VPMU's Python 2.7 with the game's packages (pygame 1.9, numpy, PyYAML) as its cabinet
/ starts it, start's __main__ with the words single_processing os_version 2021-10-14-21; the cabinet's /game/serial,
/ which the game reads, is made empty. It draws its dot display (272x102 dots at 5 pixels and a border: 1366x512)
/ itself with pygame, off screen here. The host's stand-ins it needs, and no other game gets (VPMU_PROC_STANDINS): the
/ aux port's output command, pygame's loaders and window, numpy.fromfile, sqlite3's paths, pywin32
/-------------------------------------------------------------------*/
static const int tbl_sols[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24,
  25, 26, 27, 28, 29, 30, 31, -1 };
static const int tbl_cust[] = { 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 61, 62, 63, -1 };
static const proc_tStepper tbl_steppers[] = {
  { 0, -1, 19, 0, 20, { 30, 31, 24 }, 5, 885, 0, { { 28, -PROC_FAR, 8 }, { 28, 877, PROC_FAR }, { 27, 443, PROC_FAR }, { -1 } } },
  { -1, 27, 25, 0, 26, { 28, 29, 32 }, 5, 1637, 1637, { { 21, -PROC_FAR, 16 }, { 22, -PROC_FAR, 16 }, { 24, 1621, PROC_FAR }, { -1 } } },
  { 1, -1, 33, 1, 34, { 36, 37, 38 }, 5, 126200, 0, { { 38, -PROC_FAR, 1262 }, { 39, 124938, PROC_FAR }, { -1 } } },
  { 0 }
};
PROC_INITW(tbl, 2, FLIP_SW(FLIP_L | FLIP_UR) | FLIP_SOL(FLIP_L | FLIP_UR),
  0, "SDL_VIDEODRIVER=dummy VPMU_PROC_FILES=serial VPMU_PROC_STANDINS=aux,pygame,numpy,sqlite,pywin32 "
  "start:__main__:single_processing:os_version:2021-10-14-21", NULL, 0,
  PROC_WIDTHW, PROC_HEIGHTW, "temp",
  { { 67, 65, -1, -1, -1, 64, -1, -1 }, { 3, 6, 5, 7, -1, -1, 40, 39 }, 74, 68, 66, 69, { 72, 77, 78, 76 } },
  /* the game reads a switch with polarity True inverted, and its NC switches all have it: the board sees
     the other playfield switches inverted */
  { 1, 6, 7, 8, 9, 10, 11, 13, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32,
    34, 36, 38, 39, 43, 44, 45, 46, 47, 48, 50, 51, 52, 53, 54, 55, 56, 57, 58, 60, 61, 62, 63, -1 },
  { 4, 5, -1 }, 0, -1,
  NULL, "1366x512", NULL, tbl_cust, NULL, NULL, tbl_sols, tbl_steppers)
ROM_START(tbl_115)
  ROM_REGION(0x00410000, REGION_USER1, 0)
    ROM_LOAD("game/code/config/machine.yaml", 0x00000000, 0x00013289, CRC(9d7072f1) SHA1(70ee9bef6abad6b5515b5f3a1689f86066dc9c43))
    ROM_LOAD("game/code/start.py", 0x00014000, 0x000003d9, CRC(8a9b7933) SHA1(fd16240f54373ede4880ce6c2c24c202f6b83154))
    ROM_LOAD("game/code/dp/main.pyc", 0x00015000, 0x000078fd, CRC(f841a00c) SHA1(30a780671dea406367501b1f201d347b0bfe78df))
    ROM_LOAD("game/code/game/main.pyc", 0x0001d000, 0x0000d28c, CRC(8471736d) SHA1(270d6812f7aefeae4b53d6d69ee6ada3ab6cb721))
    ROM_LOAD("game/code/game/modes/mech/bowling_stepper.pyc", 0x0002b000, 0x000041e7, CRC(0aebc1c1) SHA1(8f86afef7e9a812e1a7982488100ef5077e4f816))
    ROM_LOAD("game/code/start", 0x00030000, 0x003d90e5, CRC(63b22fe9) SHA1(638525ad480e8fcadbbbb9b9da89710808509762))
ROM_END
CORE_GAMEDEF(tbl, 115, "The Big Lebowski (1.15)", 2019, "Dutch Pinball", proc_wide, 0)

/*-------------------------------------------------------------------
/ Bride of Pinbot 2.0 (Dutch Pinball, 2014): a P-ROC in a Williams WPC machine, The Machine: Bride of Pinbot (1991),
/ its driver boards as they are, the board set for WPC. Its numbers are WPC's own, as the 1991 game's (proc_wpc):
/ switches 11-88 and the coin door's 1-8, lamps 11-88, solenoids 1-28 its coils C01-C28 (drivers 40-67), 31 the
/ flipper relay (G08, driver 79: WPC's GameOn), GI strings 1-5 (G01-G05, drivers 72-76); the flippers' coils are
/ drivers 32-35, which the game leaves alone (the buttons drive them through the relay: 45-48, proc_sync_coils), its
/ flipper buttons matrix switches 11 and 12 (no Fliptronics: SF1-SF8 read open). The update
/ (BOP2-v1.21.zip) is a cabinet's version folder, /game/1.21: a PyInstaller program for Windows, start.exe, with its libraries and data, which VPMU's Python 2.7 runs as files, as Lebowski's. An update
/ holds only what changed: the rest of the assets are a full version's (1.16), which the cabinet carried forward. Its
/ dot display (128x32 dots) it draws itself with pygame, in a process of its own, off screen here. Its menu also runs
/ the 1991 game, the maker's PinMAME on this board (pinmame/pinmamep.exe), as the cabinet does. The board is a P-ROC
/ 1.19 (fpga): that PinMAME's libpinproc reads switch events only in the layout from before 2.0 (with 2.6's, every
/ event reads as a switch closing: Start held, which quits it, and the coins stuck). The coin door's switch 22 (closed:
/ the door shut) and 24 (always closed) are closed at rest, as in the machine: the board sees them inverted (nc), as a
/ table leaves them open; the coin door key (WPC.VBS) opens the door
/-------------------------------------------------------------------*/
static const int bop2_sols[] = { 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61,
  62, 63, 64, 65, 66, 67, PROC_NONE, PROC_NONE, 79, -1 };
static const int bop2_cust[] = { -1 };
PROC_INIT_WPC(bop2, FLIP_SW(FLIP_L) | FLIP_SOL(FLIP_L),
  1, "SDL_VIDEODRIVER=dummy VPMU_PROC_FILES=serial VPMU_PROC_STANDINS=pygame,numpy,sqlite,pywin32,multiprocessing,pinmame "
  "start:__main__", NULL, 0,
  PROC_WIDTHD, PROC_HEIGHTD, NULL,
  { { 12, 11, -1, -1, -1, -1, -1, -1 }, { 34, 35, 32, 33, -1, -1, -1, -1 }, 1, 13, -1, 14, { 5, 6, 7, 8 } },
  { 22, 24, -1 }, { -1 }, 0, -1,
  NULL, "1932x588", NULL, bop2_cust, NULL, NULL, bop2_sols, NULL, 1, 1, 0x10013)
ROM_START(bop2_121)
  ROM_REGION(0x00a34000, REGION_USER1, 0)
    ROM_LOAD("game/code/config/machine.yaml", 0x00000000, 0x00006b50, CRC(81119eea) SHA1(1dcdbf4ae16c0878ba6e1a5001479b2b8bdd502a))
    ROM_LOAD("game/code/start.py", 0x00007000, 0x000001d9, CRC(7fcdec91) SHA1(824dd4f049350e1917dccb27567a08551e61704f))
    ROM_LOAD("game/code/dp/main.pyc", 0x00008000, 0x00006c7c, CRC(8694b854) SHA1(5028d7813d801bd1d9fafe3e4f5ce0910e268516))
    ROM_LOAD("game/code/game/main.pyc", 0x0000f000, 0x0000820a, CRC(f7d4a5e1) SHA1(0f76e585964864384f3a695f6718be5d6bda05b2))
    ROM_LOAD("game/code/game/modes/launcher.pyc", 0x00018000, 0x00003140, CRC(0f8da6d1) SHA1(374a51bffe860be50b76174ceeeb4f842819ef6d))
    ROM_LOAD("game/code/pinmame/pinmamep.exe", 0x0001c000, 0x00572800, CRC(e53dee82) SHA1(8c31f470615264c2c2ae7974ec14968b0ee4d7f0))
    ROM_LOAD("game/code/start.exe", 0x0058f000, 0x004a4879, CRC(bee2f2e3) SHA1(1fb1717f8b4195fc34f60c8323551134343cbd37))
ROM_END
CORE_GAMEDEF(bop2, 121, "Bride of Pinbot 2.0 (1.21)", 2014, "Dutch Pinball", proc_wpc, 0)

#endif /* HAS_PROC */
