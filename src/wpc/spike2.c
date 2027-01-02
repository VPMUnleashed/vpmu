// license:BSD-3-Clause

/************************************************************************************************
  Stern Spike 2 (2017 on: Aerosmith, Iron Maiden, Batman 66, Deadpool, Jurassic Park, ...)

  The game is a dynamically linked ARMv7-A Linux program on an i.MX6 CPU board. It draws a
  1360x768 LCD with OpenGL ES (H.264 clips decoded through gstreamer), plays its sound through
  ALSA and talks to the node boards - switches, coils, LEDs, motors - over the node bus. src/spike2
  runs that program: dynarmic's ARMv7 recompiler under Linux emulated at the system-call level,
  Stern's own dynamic linker and libraries, the hardware libraries provided by the host (OpenGL ES
  drawn by ANGLE), and the board's devices modelled from the game's own tables. A title's ROMs are
  its game folder from Stern's SD card and the root partition's files the game needs; this driver
  hands them over and connects switches, coils, LEDs, the LCD, sound and NVRAM to PinMAME.

  PinMAME numbers are the factory manual's, which the game's own tables give (as Spike 1's):
    switches 1-95           the Switch Reference numbers. The flipper buttons and EOS switches
                            (each title's own numbers, spike2_tSwitches) sit in PinMAME's flipper
                            column, so the flipper keys reach them
    switches 101-132        the CPU board's own inputs: its DIP switches 101-108 (set from the DIP
                            settings), the service buttons 109-112 (select, plus, minus, back), the
                            coin door interlock (123 on Aerosmith, 124 on Deadpool; closed while
                            the door is shut, it carries the coils' 48 V, and the service buttons
                            work only with the door open). 1001-1032 instead on a title whose own
                            switches go past 100 (Dungeons & Dragons: DIPs 1001-1008, service
                            buttons 1009-1012, interlock 1024)
    switches 96 and up      also a title's switches past 95, its topper's (Deadpool 220-222):
                            up to 32 numbers above 95 in all
    solenoids 1-32          the coils by their Driver Reference number (an older version whose
                            program has no table of them takes its parent's, by name:
                            spike2_coilNumbers)
    solenoids 51-80         a coil numbered 0 or above 32, in the order of the game's coil table
    solenoids 46, 48        the flipper outputs: the coils the game names RIGHT FLIPPER and LEFT
                            FLIPPER, which the node board fires on its own when the button closes
    solenoid 33             GAME ON, as SAM's and Spike 1's: on while the flippers' rules are on -
                            off between balls, at a tilt and after the game
    lamps 1-n               the LED channels by their Light Reference number (an RGB LED is three)
    mech 0-n                the motors and steppers the boards run on their own
  Coils and LEDs are levels: modulated outputs hold them as 0-1, the solenoid and lamp bits say
  whether they are on at all.

  The display is the LCD, a CORE_VIDEO display of 1360x768 in direct colour (800x480 for James
  Bond 60th's playfield LCD: machine driver spike2_800).

  PINMAME_DEVICES=<directory> in the environment writes the machine's devices to <directory>/<set>.csv:
  every switch, coil, servo, motor and lamp by the number a table uses, its board address as the manual
  prints it and the game's own name (spike2_write_devices).

  A machine with no NVRAM opens Stern's Guided Setup: open the coin door (End), MINUS (8) from
  Language goes round to Save & Exit, SELECT (0) saves, close the door.
************************************************************************************************/

#include "driver.h"
#include "core.h"
#include "cpuintrf.h"
#include "usrintrf.h"
#include "spike2.h"
#include "../spike2/spike2_public.h"
#ifdef LIBPINMAME
#include "../libpinmame/customs.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>

#if HAS_SPIKE2

#define SPIKE2_AUDIO_RATE 48000
#define SPIKE2_MAXCOILS   64
#define SPIKE2_MAXLEDS    1024 /* Foo Fighters LE has 721 channels, the optional boards' with them */
#define SPIKE2_MAXMOTORLEDS 8
#define SPIKE2_LED_MOTOR  0x80 /* an LED channel's kind when it drives a motor (Deadpool's disco ball): its number is the Motor Reference */
#define SPIKE2_MAXFILES   2048
#define SPIKE2_FIRSTCUSTSOL CORE_FIRSTCUSTSOL /* solenoid 51 */
#define SPIKE2_NCUSTSOLS  (CORE_MODOUT_SOL_MAX - SPIKE2_FIRSTCUSTSOL + 1)
#define SPIKE2_GAMEONSOL  33   /* GAME ON, as SAM's and Spike 1's: the flippers enabled - their rules on */
#define SPIKE2_GAMEONBIT  0x10 /* its bit in solenoids2, where the core takes SAM's */

/* The numbers a title's manual gives the switches PinMAME's keys reach; they differ between titles */
typedef struct {
  int flip[8];   /* left button, right button, left EOS, right EOS, then the same for the upper flippers (0: none) */
  int coin[4];   /* left, right, center, fourth */
  int tilt, slam;
} spike2_tSwitches;
#define SPIKE2_SWITCHES(lbutton, rbutton, leos, reos, ulbutton, urbutton, uleos, ureos, coin1, coin2, coin3, coin4, tilt, slam) \
  { { lbutton, rbutton, leos, reos, ulbutton, urbutton, uleos, ureos }, { coin1, coin2, coin3, coin4 }, tilt, slam }

/* What a title adds to core_tGameData: its game folder's name (the program runs as
   /games/<folder>/game), its switch numbers, and the boards its program calls optional that this
   model has (SPIKE2_BOARD(n) for node n: an LE's own equipment, which the program serves every
   model with; or an accessory: the backbox speaker lights, node 7, and the cabinet lights, node 2,
   fitted on every title that has lamps for them) */
typedef struct {
  core_tGameData core;
  const char *folder;
  spike2_tSwitches sw;
  unsigned boards;
  int lcdWidth, lcdHeight;
  int miniWidth, miniHeight; /* the other display's, 0 for the mini LCD's or none */
  int tvWidth, tvHeight;     /* Villain Vision's (an lcdnode's stills, PinMAME's display 1), 0 for none */
  const char *model;         /* the model a blank cabinet record (EEPROM 0x50 0-51) names, NULL: none
                                (spike2_pinmame_set_model) */
  int speakerShift;          /* added to the speaker lights' lamp numbers (node 7) where the game's own
                                are other lamps' too (Foo Fighters), 0: the game's own */
} spike2_tGameData;
#define SPIKE2_BOARD(node) (1u << (node))

/* the sound's FIFO (see "sound" below) */
#define SPIKE2_FIFO 16384 /* stereo frames */
#define SPIKE2_FADE 256   /* frames to fade out or in, about 5 ms */
#define SPIKE2_SETTLE 10  /* s the machine runs before a stall makes the wait longer */
#define SPIKE2_CALM 30    /* s without a stall, and the wait is the shortest again */
static struct { INT16 s[2 * SPIKE2_FIFO]; int head, count, primed, rate, mark, fade, trim, pending, grew; INT16 last[2]; unsigned dry, stalls, gap, calm; } fifo;

static const spike2_tGameData *spike2_game(void) { return (const spike2_tGameData *)core_gameData; }

static struct {
  int running, warned;
  unsigned lastFrames;    /* the log's speed line: how things were at the last one */
  double lastWall;
  unsigned long long lastRun, lastPictures;
  int jitOpen;            /* the list of translated blocks is in use and its file left empty (spike2_save_blocks()) */
  int sw[256];            /* the title's switch numbers, and how many */
  int nsw;
  UINT8 swState[256];     /* each switch as last handed to the machine */
  int swM[256];           /* its matrix entry */
  UINT32 swSeen[256];     /* and the count of changes to it as of the last look */
  UINT8 swAgain[256];     /* 1: the last look found a change half made and left it for this one */
  UINT8 swWait[256];      /* looks to leave it alone: a press that came and went between two looks lasts its time */
  int coilSol[SPIKE2_MAXCOILS]; /* the PinMAME solenoid of coil k, 0 if the game has no coil k */
  UINT8 coilWasOn[SPIKE2_MAXCOILS]; /* for the log: pulses of each coil since the last heartbeat */
  UINT32 coilPulses[SPIKE2_MAXCOILS];
  int coilOf[CORE_MODOUT_SOL_MAX + 1]; /* and back: the coil of solenoid s, -1 for none */
  int flipCoil[2];        /* left, right: the flipper's coil, -1 for none */
  int startSw;
  int interlockSw;        /* the coin door interlock (Aerosmith 123, Deadpool 124), -1 for none */
  int dipSw[8];           /* the CPU board's DIP switches 1-8, -1 for none */
  int serviceSw[4];       /* its service buttons: back, minus, plus, select; -1 for none */
  int hiSw[32];           /* the title's numbers above 95 in ascending order: matrix entries 96 on */
  int nHiSw;
  unsigned nLeds;
  unsigned audioRate;
  int ledLamp[SPIKE2_MAXLEDS]; /* the lamp number of LED channel k, 0 for none */
  int ledShares[SPIKE2_MAXLEDS]; /* the next LED channel with channel k's lamp number (a ring), -1 when k has it alone */
  int motorLed[SPIKE2_MAXMOTORLEDS]; /* the LED channel that drives motor n (its Motor Reference number), -1 for none */
  int mech[SPIKE2_MAXMOTORLEDS]; /* mech n as of the last frame: the host asks from its own thread */
  unsigned frames;        /* PinMAME frames the machine has run (the log's heartbeat) */
  cycles_t start;         /* osd_cycles() when it started: the heartbeat's wall clock */
  UINT32 lcdDrawn, miniDrawn; /* the LCD's and the other display's picture drawn last (core_video_key) */
} locals;

static int spike2_stream = -1; /* the sound stream's first channel, the left; the right follows */

/* The subsystem's log into PinMAME's own: under libpinmame its host keeps it (VPX: vpinball.log) */
#ifdef LIBPINMAME
extern void libpinmame_log_info(const char *format, ...);
static void spike2_log(const char *line) { libpinmame_log_info("Spike 2: %s", line); }
#else
static void spike2_log(const char *line) { logerror("Spike 2: %s\n", line); }
#endif

/* The machine's NVRAM block between the NVRAM handler and the machine: PinMAME reads the file
   before MACHINE_INIT and writes it after MACHINE_STOP, when the machine is gone */
static UINT8 *nvBlock;
static unsigned nvSize;

/*-------------------------------------------------
/  the CPU: the game program, run for PinMAME's cycles
/-------------------------------------------------*/
int spike2cpu_ICount;

void spike2cpu_init(void) {}
void spike2cpu_reset(void *param) { (void)param; }
void spike2cpu_exit(void) {}

static void spike2_save_blocks(int empty);

int spike2cpu_execute(int cycles)
{
  spike2cpu_ICount = cycles;
  if (locals.running) spike2_pinmame_run(cycles);
  if (locals.jitOpen && spike2_pinmame_blocks_settled()) {
    locals.jitOpen = 0;
    spike2_save_blocks(0);
  }
  spike2cpu_ICount = 0;
  return cycles;
}

/* cpuintrf_init_cpu() refuses a CPU without a context, though this one keeps its own */
unsigned spike2cpu_get_context(void *dst) { (void)dst; return sizeof(void *); }
void spike2cpu_set_context(void *src) { (void)src; }
unsigned spike2cpu_get_reg(int regnum) { (void)regnum; return 0; }
void spike2cpu_set_reg(int regnum, unsigned val) { (void)regnum; (void)val; }
void spike2cpu_set_irq_line(int irqline, int state) { (void)irqline; (void)state; }
void spike2cpu_set_irq_callback(int (*callback)(int irqline)) { (void)callback; }

const char *spike2cpu_info(void *context, int regnum)
{
  (void)context;
  switch (regnum) {
  case CPU_INFO_NAME: return "Spike 2";
  case CPU_INFO_FAMILY: return "Cortex-A9 (ARMv7-A) Linux";
  case CPU_INFO_VERSION: return "1.0";
  case CPU_INFO_FILE: return __FILE__;
  case CPU_INFO_CREDITS: return "dynarmic; Linux at the system-call level";
  }
  return "";
}

unsigned spike2cpu_dasm(char *buffer, unsigned pc) { (void)pc; strcpy(buffer, "???"); return 4; }

static MEMORY_READ32_START(spike2_readmem)
  { 0x00000000, 0x00000003, MRA32_NOP },
MEMORY_END

static MEMORY_WRITE32_START(spike2_writemem)
  { 0x00000000, 0x00000003, MWA32_NOP },
MEMORY_END

/*-------------------------------------------------
/  switch numbers <-> PinMAME's matrix (16 columns of 8)
/    0-95     matrix entries 0-95, except that the title's flipper switches and the numbers 88-95
/             trade places: the flipper switches go to column 11, PinMAME's flipper column
/    96 on    columns 12-15: the numbers above 95 the title has (the CPU board's inputs, cabinet
/             switches past 95, a topper's), in ascending order; 127 also takes any number the
/             game does not have
/-------------------------------------------------*/
static int spike2_flipSlot(int k)
{
  const int *flip = spike2_game()->sw.flip;
  static const int slot[8] = { 3, 1, 2, 0, 7, 5, 6, 4 }; /* entry 88 + k holds flip[slot[k]] */
  return flip[slot[k]];
}

static int spike2_swap(int n)
{
  int k;
  for (k = 0; k < 8; k++) {
    const int flip = spike2_flipSlot(k);
    if (!flip) continue;
    if (n == flip) return 88 + k;
    if (n == 88 + k) return flip;
  }
  return n;
}

static int spike2_sw2m(int no)
{
  int i;
  if (no >= 0 && no <= 95) return spike2_swap(no);
  for (i = 0; i < locals.nHiSw; i++) if (locals.hiSw[i] == no) return 96 + i;
  return 127;
}

static int spike2_m2sw(int col, int row)
{
  const int m = col * 8 + row;
  return m < 96 ? spike2_swap(m) : m - 96 < locals.nHiSw ? locals.hiSw[m - 96] : 0;
}

/* lamp n <-> matrix entry n - 1; the core passes and expects matrix columns counted from 1 */
static int spike2_lamp2m(int no) { return no + 7; }
static int spike2_m2lamp(int col, int row) { return (col - 1) * 8 + row + 1; }

/*-------------------------------------------------
/  the cabinet keys
/-------------------------------------------------*/
#define SPIKE2_COMPORTS \
  PORT_START /* 2: CORE_COREINPORT */ \
    COREPORT_BITDEF(  0x0001, IPT_COIN1,        IP_KEY_DEFAULT) \
    COREPORT_BITDEF(  0x0002, IPT_COIN2,        IP_KEY_DEFAULT) \
    COREPORT_BITDEF(  0x0004, IPT_COIN3,        KEYCODE_3) \
    COREPORT_BITDEF(  0x0008, IPT_COIN4,        KEYCODE_4) \
    COREPORT_BIT(     0x0010, "Back",           KEYCODE_7) \
    COREPORT_BIT(     0x0020, "Minus",          KEYCODE_8) \
    COREPORT_BIT(     0x0040, "Plus",           KEYCODE_9) \
    COREPORT_BIT(     0x0080, "Select",         KEYCODE_0) \
    COREPORT_BITTOG(  0x0100, "Coin Door",      KEYCODE_END) \
    COREPORT_BITDEF(  0x0200, IPT_START1,       IP_KEY_DEFAULT) \
    COREPORT_BIT(     0x0400, "Tilt",           KEYCODE_INSERT) \
    COREPORT_BIT(     0x0800, "Slam Tilt",      KEYCODE_HOME) \
  PORT_START /* 3: the CPU board's DIP switches (switches 101-108), read through core_getDip(0) */ \
    COREPORT_DIPNAME( 0x0001, 0x0000, "DIP 1") COREPORT_DIPSET(0x0000, DEF_STR(Off)) COREPORT_DIPSET(0x0001, DEF_STR(On)) \
    COREPORT_DIPNAME( 0x0002, 0x0000, "DIP 2") COREPORT_DIPSET(0x0000, DEF_STR(Off)) COREPORT_DIPSET(0x0002, DEF_STR(On)) \
    COREPORT_DIPNAME( 0x0004, 0x0000, "DIP 3") COREPORT_DIPSET(0x0000, DEF_STR(Off)) COREPORT_DIPSET(0x0004, DEF_STR(On)) \
    COREPORT_DIPNAME( 0x0008, 0x0000, "DIP 4") COREPORT_DIPSET(0x0000, DEF_STR(Off)) COREPORT_DIPSET(0x0008, DEF_STR(On)) \
    COREPORT_DIPNAME( 0x0010, 0x0000, "DIP 5") COREPORT_DIPSET(0x0000, DEF_STR(Off)) COREPORT_DIPSET(0x0010, DEF_STR(On)) \
    COREPORT_DIPNAME( 0x0020, 0x0000, "DIP 6") COREPORT_DIPSET(0x0000, DEF_STR(Off)) COREPORT_DIPSET(0x0020, DEF_STR(On)) \
    COREPORT_DIPNAME( 0x0040, 0x0000, "DIP 7") COREPORT_DIPSET(0x0000, DEF_STR(Off)) COREPORT_DIPSET(0x0040, DEF_STR(On)) \
    COREPORT_DIPNAME( 0x0080, 0x0000, "DIP 8") COREPORT_DIPSET(0x0000, DEF_STR(Off)) COREPORT_DIPSET(0x0080, DEF_STR(On))

static SWITCH_UPDATE(spike2)
{
  const spike2_tSwitches *sw = &spike2_game()->sw;
  int i;
  if (!inports) return;
  for (i = 0; i < 4; i++) if (sw->coin[i]) core_setSw(sw->coin[i], inports[CORE_COREINPORT] & (0x0001 << i));
  for (i = 0; i < 4; i++) if (locals.serviceSw[i] >= 0) core_setSw(locals.serviceSw[i], inports[CORE_COREINPORT] & (0x0010 << i)); /* back, minus, plus, select */
  if (locals.interlockSw >= 0) core_setSw(locals.interlockSw, !(inports[CORE_COREINPORT] & 0x0100)); /* closed while the door is shut */
  if (locals.startSw >= 0) core_setSw(locals.startSw, inports[CORE_COREINPORT] & 0x0200);
  core_setSw(sw->tilt, inports[CORE_COREINPORT] & 0x0400);
  core_setSw(sw->slam, inports[CORE_COREINPORT] & 0x0800);
}

/*-------------------------------------------------
/  the I/O, once a frame
/-------------------------------------------------*/
/* Switches in and coils out every millisecond (SPIKE2_IO_HZ): a flipper button reaches the board,
   which fires the flipper itself, and the coil reaches the table, within a millisecond each way -
   once a frame was up to 16.7 ms each. The lamps, the mechs and the sound rate go once a frame */
#define SPIKE2_IO_HZ 1000

/* A table sets switches from its own thread, and VPX runs a frame's physics in a burst: a fast ball
   through a trigger closes and opens it within a fraction of a millisecond, between two looks here.
   The core counts each change, so such a closure still reaches the machine - closed, then open.
   The machine runs in bursts too (a frame's milliseconds at once, then a wait for the clock), so a
   flipper button tapped for 15 ms can come and go between two looks: the change now and the change
   back at once fired the flipper for 0 ms (the boards fire it while its button is in), 1 tap in 4 in
   our harness. The time of each change, on the table's clock, gives such a press its length here */
static volatile UINT32 spike2_swChanges[128];
static volatile UINT32 spike2_swAtUs[128][2]; /* change k of switch m came at [m][k & 1] (wall, us) */
#define SPIKE2_MAXWAIT 250                    /* looks: the longest press kept so */

static void spike2_swChanged(int m)
{
  if (m >= 0 && m < 128) {
    spike2_swAtUs[m][spike2_swChanges[m] & 1] = spike2_pinmame_wall_us();
    spike2_swChanges[m]++;
  }
}

static void spike2_sync_switches_coils(void)
{
  int i;
  UINT32 sols = 0, sols2;
  for (i = 0; i < locals.nsw; i++) {
    UINT32 changes, ahead, us, looks;
    UINT8 closed;
    int moved;
    if (locals.swWait[i]) { /* a short press still lasting */
      locals.swWait[i]--;
      continue;
    }
    /* the count, then the level. core_setSw clears the bit, sets the level and only then counts, so
       a level that disagrees with the count's parity is a change half made: it waits for the next
       look, which takes what it finds - also a change made without core_setSw, which is never counted */
    changes = spike2_swChanges[locals.swM[i]];
    closed = core_getSw(locals.sw[i]) ? 1 : 0;
    moved = closed != locals.swState[i];
    ahead = changes - locals.swSeen[i];
    if (moved != (int)(ahead & 1) && !locals.swAgain[i]) {
      locals.swAgain[i] = 1;
      continue;
    }
    locals.swAgain[i] = 0;
    if (moved) {
      locals.swState[i] = closed;
      spike2_pinmame_set_switch(locals.sw[i], closed);
      /* three changes or more: the last now, the presses before it from the next look on */
      locals.swSeen[i] = ahead >= 3 ? locals.swSeen[i] + 1 : changes;
    } else if (ahead) {
      /* changed and changed back since the last look: the change now, the change back as many looks
         on as it came after it (1 at least), and any further presses after that */
      us = ahead >= 2 ? spike2_swAtUs[locals.swM[i]][(changes - 1) & 1] - spike2_swAtUs[locals.swM[i]][changes & 1] : 0;
      looks = (us + 500) / (1000000 / SPIKE2_IO_HZ);
      locals.swState[i] = !closed;
      spike2_pinmame_set_switch(locals.sw[i], !closed);
      locals.swSeen[i]++;
      locals.swWait[i] = (UINT8)(looks <= 1 ? 0 : (looks > SPIKE2_MAXWAIT ? SPIKE2_MAXWAIT : looks) - 1);
    }
  }
  /* coils */
  for (i = 0; i < SPIKE2_MAXCOILS; i++) {
    const int sol = locals.coilSol[i];
    if (sol) {
      const unsigned level = spike2_pinmame_coil_level(i);
      if (level && !locals.coilWasOn[i]) locals.coilPulses[i]++;
      locals.coilWasOn[i] = level != 0;
      coreGlobals.physicOutputState[CORE_MODOUT_SOL0 + sol - 1].value = level / 255.0f;
      if (level && sol <= 32) sols |= CORE_SOLBIT(sol);
    }
  }
  coreGlobals.solenoids = coreGlobals.pulsedSolState = sols;
  /* written once, below: a table reads it from its own thread at any time, and bits cleared here to be set again a
     moment later would show it GAME ON and a held flipper going off and on */
  sols2 = coreGlobals.solenoids2 & ~(UINT32)(CORE_LLFLIPSOLBITS | CORE_LRFLIPSOLBITS | SPIKE2_GAMEONBIT);
  if (locals.flipCoil[0] >= 0 && spike2_pinmame_coil_level(locals.flipCoil[0])) sols2 |= CORE_LLFLIPSOLBITS;
  if (locals.flipCoil[1] >= 0 && spike2_pinmame_coil_level(locals.flipCoil[1])) sols2 |= CORE_LRFLIPSOLBITS;
  /* GAME ON: the flippers enabled. The game puts the flippers' rules on the boards - with the slings'
     and pops' - while a ball is in play, and takes them off when it drains, at a tilt and when the
     game ends, so a table switches its own slings and pops with it (vpmNudge.SolGameOn) */
  {
    const int gameOn = (locals.flipCoil[0] >= 0 && spike2_pinmame_coil_reflex_armed(locals.flipCoil[0]))
                    || (locals.flipCoil[1] >= 0 && spike2_pinmame_coil_reflex_armed(locals.flipCoil[1]));
    if (gameOn) sols2 |= SPIKE2_GAMEONBIT;
    coreGlobals.solenoids2 = sols2;
    coreGlobals.physicOutputState[CORE_MODOUT_SOL0 + SPIKE2_GAMEONSOL - 1].value = gameOn ? 1.0f : 0.0f;
  }
}

static INTERRUPT_GEN(spike2_io)
{
  if (locals.running) spike2_sync_switches_coils();
}

/* a lamp number several LED channels have: a board motor's drive line there gives way to a light, so the
   lamp is the light's. Batman 66's turntable and crane lines are 1-6, its Coin Enable, START, tournament
   START and Action Button R/G/B; Elvira's motors 1-5, Stranger Things 1.12's screen ramp 1-2, Aerosmith
   1.15's motor 1-3. Each channel wrote the lamp in turn, so the motor's lines, after the cabinet's in the
   game's table, kept those lamps dark. Two lights, or two drive lines, on one number: the last one's level */
static int spike2_led_gives_way(int i)
{
  int j;
  if (locals.ledShares[i] < 0 || !spike2_pinmame_led_drives_motor((unsigned)i)) return 0;
  for (j = locals.ledShares[i]; j != i; j = locals.ledShares[j])
    if (!spike2_pinmame_led_drives_motor((unsigned)j)) return 1;
  return 0;
}

static void spike2_sync_io(void)
{
  UINT8 matrix[CORE_MAXLAMPCOL];
  int i;
  /* the DIP switches from the DIP settings, then the switches and coils as every millisecond */
  const int dips = core_getDip(0);
  for (i = 0; i < 8; i++) if (locals.dipSw[i] >= 0) core_setSw(locals.dipSw[i], (dips >> i) & 1);
  spike2_sync_switches_coils();
  /* LEDs */
  memset(matrix, 0, sizeof(matrix));
  for (i = 0; i < (int)locals.nLeds; i++) {
    const int lamp = locals.ledLamp[i] - 1;
    if (lamp >= 0 && !spike2_led_gives_way(i)) {
      const unsigned level = spike2_pinmame_led_level(i);
      coreGlobals.physicOutputState[CORE_MODOUT_LAMP0 + lamp].value = level / 255.0f;
      if (level) matrix[lamp / 8] |= 1 << (lamp % 8);
    }
  }
  /* each column written once: a table reads them from its own thread, and must not see lit lamps go off in between */
  for (i = 0; i < CORE_MAXLAMPCOL; i++) coreGlobals.lampMatrix[i] = matrix[i];
  /* the sound stream at the game's rate */
  {
    const unsigned rate = spike2_pinmame_audio_rate();
    if (spike2_stream >= 0 && rate && rate != locals.audioRate) {
      stream_set_sample_rate(spike2_stream, rate);
      stream_set_sample_rate(spike2_stream + 1, rate);
      locals.audioRate = rate;
    }
  }
}

static int spike2_mech(int mechNo);
static void spike2_devices_again(void);

static INTERRUPT_GEN(spike2_vblank)
{
  char reason[128];
  int i;
  if (locals.running) {
    spike2_sync_io();
    for (i = 0; i < SPIKE2_MAXMOTORLEDS; i++) locals.mech[i] = spike2_mech(i);
    if (locals.frames % 60 == 0) spike2_devices_again();
    /* the log: how the first minute goes, then once a minute - frames run, the pictures the game has
       shown, and the wall-clock time they took (more than the frames' own: the machine falls behind) */
    locals.frames++;
    if (locals.frames == 60 || locals.frames == 300 || locals.frames == 900 || locals.frames == 1800 || locals.frames % 3600 == 0) {
      char line[1024], counters[320], tally[2048];
      const char *t;
      unsigned held, from_files;
      const double wall = (double)(osd_cycles() - locals.start) / (double)osd_cycles_per_second();
      spike2_pinmame_memory(&held, &from_files);
      snprintf(line, sizeof(line), "%u frames run (%.0f s), %u LCD pictures, %.0f s of wall-clock time; guest memory %u MB (%u MB from the set's files); sound ran dry %u times, %u of them stalls (now waits %d ms)",
        locals.frames, locals.frames / 60.0, spike2_pinmame_lcd(NULL), wall, held, from_files, fifo.dry, fifo.stalls, fifo.mark * 1000 / (int)(locals.audioRate ? locals.audioRate : SPIKE2_AUDIO_RATE));
      spike2_log(line);
      /* how fast that was since the last line, and where the time went: a machine at work nearly all the time
         is more than the PC can do on one core; one with time to spare waited for something else */
      {
        unsigned long long run, pictures;
        const double since = wall - locals.lastWall;
        spike2_pinmame_work(&run, &pictures);
        if (since > 0.0) {
          snprintf(line, sizeof(line), "speed %.0f%% since the last line: %.1f s for %.1f s of the game; the machine was at work %.0f%% of the time, %.0f%% on the clips' pictures",
            100.0 * (locals.frames - locals.lastFrames) / 60.0 / since, since, (locals.frames - locals.lastFrames) / 60.0,
            (double)(run - locals.lastRun) / since / 1e7, (double)(pictures - locals.lastPictures) / since / 1e7);
          spike2_log(line);
        }
        locals.lastFrames = locals.frames;
        locals.lastWall = wall;
        locals.lastRun = run;
        locals.lastPictures = pictures;
      }
      spike2_pinmame_counters(counters, sizeof(counters));
      snprintf(line, sizeof(line), "counters: %s", counters);
      spike2_log(line);
      /* the solenoids' pulses since the last heartbeat */
      {
        int k, at = 0;
        tally[0] = 0;
        for (k = 0; k < SPIKE2_MAXCOILS && at < (int)sizeof(tally) - 16; k++)
          if (locals.coilSol[k] && locals.coilPulses[k]) {
            at += snprintf(tally + at, sizeof(tally) - at, "%s%dx%u", at ? " " : "", locals.coilSol[k], (unsigned)locals.coilPulses[k]);
            locals.coilPulses[k] = 0;
          }
        snprintf(line, sizeof(line), "solenoid pulses: %.900s", at ? tally : "none");
        spike2_log(line);
      }
      /* the switches the game was shown closing since the last heartbeat, in lines of up to ~700 characters */
      spike2_pinmame_switch_tally(tally, sizeof(tally));
      for (t = tally; *t; ) {
        int n = (int)strlen(t);
        if (n > 700) { n = 700; while (n > 0 && t[n] != ' ') n--; if (!n) n = 700; }
        snprintf(line, sizeof(line), "switch closures: %.*s", n, t);
        spike2_log(line);
        t += n;
        while (*t == ' ') t++;
      }
    }
    if (!locals.warned && !spike2_pinmame_running(reason, sizeof(reason))) {
      locals.warned = 1;
      usrintf_showmessage_secs(30, "Spike 2: the game program stopped: %s", reason);
      spike2_log(reason);
    }
  }
  core_updateSw(0); /* the flippers are the node boards' own (FLIP_SOL), see spike2_sync_io */
}

/* mech n: the n-th motor or stepper the boards run themselves (its position - a motor channel's drive,
   -1/0/+1, or the place of a toy the library moves: 0-1000 from A to B, or 0-359 degrees), then each toy
   the library moves that a coil or LED lines drive (its place, in the library's order; none with
   SPIKE2_TOYS=0), else the motor whose Motor Reference is n when an LED channel drives it (its level, 0-255:
   Deadpool's disco ball is 1). A board that runs a motor names its own drive lines as motor LEDs
   too (Jurassic Park's Stepper Ph0, Motor A Enable ...): those are the board's, not the table's */
static int spike2_mech(int mechNo)
{
  int position = 0;
  if (!locals.running || mechNo < 0) return 0;
  if (spike2_pinmame_motor((unsigned)mechNo, &position, NULL)) return position;
  if (mechNo < SPIKE2_MAXMOTORLEDS && locals.motorLed[mechNo] >= 0)
    return (int)spike2_pinmame_led_level((unsigned)locals.motorLed[mechNo]);
  return 0;
}

/* what spike2_sync_io took of it this frame: the host (a VPX table's GetMech) asks from its own
   thread while the machine's runs and changes the boards' motors */
static int spike2_getMech(int mechNo)
{
  return mechNo >= 0 && mechNo < SPIKE2_MAXMOTORLEDS ? locals.mech[mechNo] : 0;
}

/* the coils PinMAME numbers 51 on: a coil numbered 0 or above 32 */
static int spike2_getSol(int solNo)
{
  if (solNo < SPIKE2_FIRSTCUSTSOL || solNo > CORE_MODOUT_SOL_MAX || locals.coilOf[solNo] < 0) return 0;
  return (int)spike2_pinmame_coil_level(locals.coilOf[solNo]);
}

/*-------------------------------------------------
/  the LCD: the game's latest frame into the screen, in direct colour
/-------------------------------------------------*/
#include "../spike2/spike2_lcd.h"

static PINMAME_VIDEO_UPDATE(spike2_lcd_video)
{
  const int width = spike2_game()->lcdWidth, height = spike2_game()->lcdHeight;
  int y;
  (void)cliprect;
  const unsigned frames = spike2_pinmame_lcd(NULL); /* before the view: a frame landing in between is drawn again next time */
  const UINT8 *bgra = spike2_pinmame_lcd_view(width, height);
  if (core_video_key(&locals.lcdDrawn, bgra ? frames : 0) && CORE_VIDEO_KEEP_UNCHANGED) return; /* the same picture: hosts skip it */
  if (!bgra) { fillbitmap(bitmap, 0, NULL); return; }
  for (y = 0; y < height && layout->top + y < bitmap->height; y++) {
    const UINT8 *src = bgra + (size_t)y * width * 4;
    if (bitmap->depth == 32) {
      UINT32 *line = (UINT32 *)bitmap->line[layout->top + y] + layout->left;
      const int available = bitmap->width - layout->left;
      if (available > 0) memcpy(line, src, (size_t)(available < width ? available : width) * 4); /* b,g,r,x: the screen's own words */
    } else {
      UINT16 *line = (UINT16 *)bitmap->line[layout->top + y] + layout->left;
      const int available = bitmap->width - layout->left;
      spike2_bgra_to_555(line, src, available < width ? available : width);
    }
  }
}

/* The LCD. Declaring it as CORE_VIDEO is what tells the core there is a display at all, as
   Pinball 2000's does (src/wpc/p2k.c) */
static core_tLCDLayout spike2_lcd[] = {
  {0, 0, SPIKE2_LCD_HEIGHT, SPIKE2_LCD_WIDTH, CORE_VIDEO, (genf *)spike2_lcd_video, NULL},
  {0}
};
static core_tLCDLayout spike2_lcd800[] = {
  {0, 0, 480, 800, CORE_VIDEO, (genf *)spike2_lcd_video, NULL},
  {0}
};

/* The board's display 2, below the LCD: PinMAME's display 1. Star Wars' playfield mini LCD, Stranger
   Things LE's projector, the screen in The Mandalorian's topper; a layout's start and length are the
   picture's height and width. mirrored: left and right swapped */
static void spike2_draw_mini(struct mame_bitmap *bitmap, const core_tLCDLayout *layout, int mirrored)
{
  const int width = layout->length, height = layout->start;
  const int room = bitmap->width - layout->left, shown = room < width ? room : width;
  int x, y;
  const unsigned frames = spike2_pinmame_mini_lcd(NULL); /* before the view: a frame landing in between is drawn again next time */
  const UINT8 *bgra = spike2_pinmame_mini_lcd_view(width, height);
  if (core_video_key(&locals.miniDrawn, bgra ? frames : 0) && CORE_VIDEO_KEEP_UNCHANGED) return; /* the same picture: hosts skip it */
  if (shown <= 0) return;
  for (y = 0; y < height && layout->top + y < bitmap->height; y++) {
    const UINT8 *src = bgra ? bgra + (size_t)y * width * 4 : NULL; /* none until the game draws on it: dark */
    if (bitmap->depth == 32) { /* b,g,r,x: the screen's own words */
      UINT32 *line = (UINT32 *)bitmap->line[layout->top + y] + layout->left;
      if (!src) memset(line, 0, (size_t)shown * 4);
      else if (!mirrored) memcpy(line, src, (size_t)shown * 4);
      else {
        const UINT32 *words = (const UINT32 *)src;
        for (x = 0; x < shown; x++) line[x] = words[width - 1 - x];
      }
    } else {
      UINT16 *line = (UINT16 *)bitmap->line[layout->top + y] + layout->left;
      if (!src) memset(line, 0, (size_t)shown * 2);
      else for (x = 0; x < shown; x++) {
        const UINT8 *c = src + 4 * (size_t)(mirrored ? width - 1 - x : x);
        line[x] = (UINT16)(((c[2] >> 3) << 10) | ((c[1] >> 3) << 5) | (c[0] >> 3));
      }
    }
  }
}

static PINMAME_VIDEO_UPDATE(spike2_mini_video) { (void)cliprect; spike2_draw_mini(bitmap, layout, 0); }
static PINMAME_VIDEO_UPDATE(spike2_mirrored_video) { (void)cliprect; spike2_draw_mini(bitmap, layout, 1); }

static core_tLCDLayout spike2_lcd_mini[] = {
  {0, 0, SPIKE2_LCD_HEIGHT, SPIKE2_LCD_WIDTH, CORE_VIDEO, (genf *)spike2_lcd_video, NULL},
  {SPIKE2_LCD_HEIGHT, 0, SPIKE2_MINI_HEIGHT, SPIKE2_MINI_WIDTH, CORE_VIDEO, (genf *)spike2_mini_video, NULL},
  {0}
};

static core_tLCDLayout spike2_lcd_projector[] = {
  {0, 0, SPIKE2_LCD_HEIGHT, SPIKE2_LCD_WIDTH, CORE_VIDEO, (genf *)spike2_lcd_video, NULL},
  {SPIKE2_LCD_HEIGHT, 0, SPIKE2_PROJECTOR_HEIGHT, SPIKE2_PROJECTOR_WIDTH, CORE_VIDEO, (genf *)spike2_mini_video, NULL},
  {0}
};

/* Venom's display on the board's HDMI output, 800x480 (the size the game sets on /dev/fb2), in the
   projector's place: PinMAME's display 1 (machine driver spike2_projector) */
#define SPIKE2_HDMI800_WIDTH  800
#define SPIKE2_HDMI800_HEIGHT 480
static core_tLCDLayout spike2_lcd_hdmi800[] = {
  {0, 0, SPIKE2_LCD_HEIGHT, SPIKE2_LCD_WIDTH, CORE_VIDEO, (genf *)spike2_lcd_video, NULL},
  {SPIKE2_LCD_HEIGHT, 0, SPIKE2_HDMI800_HEIGHT, SPIKE2_HDMI800_WIDTH, CORE_VIDEO, (genf *)spike2_mini_video, NULL},
  {0}
};

/* The screen in The Mandalorian's topper is on the same HDMI output, 1280x800: PinMAME's display 1 too.
   The player sees it in a pane of glass, so the game draws it mirrored: the host gets it as the player
   sees it */
static core_tLCDLayout spike2_lcd_topper[] = {
  {0, 0, SPIKE2_LCD_HEIGHT, SPIKE2_LCD_WIDTH, CORE_VIDEO, (genf *)spike2_lcd_video, NULL},
  {SPIKE2_LCD_HEIGHT, 0, SPIKE2_TOPPER_HEIGHT, SPIKE2_TOPPER_WIDTH, CORE_VIDEO, (genf *)spike2_mirrored_video, NULL},
  {0}
};

/* Batman 66's Villain Vision, below the LCD: PinMAME's display 1. The board shows stills it holds
   itself, which are not on the card: the picture comes from a folder beside the set, <set>_tv,
   <number>.ppm each (spike2_pinmame_set_tv); black while it shows none */
#define SPIKE2_TV_WIDTH  320
#define SPIKE2_TV_HEIGHT 240
static PINMAME_VIDEO_UPDATE(spike2_tv_video)
{
  static UINT8 bgra[SPIKE2_TV_WIDTH * SPIKE2_TV_HEIGHT * 4];
  const int width = layout->length, height = layout->start;
  int x, y;
  (void)cliprect;
  if (!spike2_pinmame_tv_picture(bgra)) memset(bgra, 0, sizeof(bgra));
  for (y = 0; y < height && layout->top + y < bitmap->height; y++) {
    const UINT8 *src = bgra + (size_t)y * width * 4;
    if (bitmap->depth == 32) {
      UINT32 *line = (UINT32 *)bitmap->line[layout->top + y] + layout->left;
      const int available = bitmap->width - layout->left;
      if (available > 0) memcpy(line, src, (size_t)(available < width ? available : width) * 4); /* b,g,r,x: the screen's own words */
    } else {
      UINT16 *line = (UINT16 *)bitmap->line[layout->top + y] + layout->left;
      for (x = 0; x < width && layout->left + x < bitmap->width; x++, src += 4)
        line[x] = (UINT16)(((src[2] >> 3) << 10) | ((src[1] >> 3) << 5) | (src[0] >> 3));
    }
  }
}

static core_tLCDLayout spike2_lcd_tv[] = {
  {0, 0, SPIKE2_LCD_HEIGHT, SPIKE2_LCD_WIDTH, CORE_VIDEO, (genf *)spike2_lcd_video, NULL},
  {SPIKE2_LCD_HEIGHT, 0, SPIKE2_TV_HEIGHT, SPIKE2_TV_WIDTH, CORE_VIDEO, (genf *)spike2_tv_video, NULL},
  {0}
};

/*-------------------------------------------------
/  sound: the game's two cards mixed to 16-bit stereo at the main card's rate (48 kHz), through
/  a FIFO that starts playing once 1/30 s is waiting, as Spike 1's (see src/wpc/spike1.c). When the
/  machine falls behind and it runs dry, the sound fades out over a few ms rather than holding
/  its last sample (a click going in and another coming out), fades back in, and waits for 1/60 s
/  more each time (up to 1/8 s): the attract mode's clips stall the machine now and then. The
/  wait is how late every sound is from then on, so it grows for stalls only: not in the
/  machine's first SPIKE2_SETTLE s (every title runs dry two or three times as it starts), and
/  not when the FIFO stays dry half a second - the game has stopped writing sound (D&D's attract
/  mode goes quiet for minutes), and that is no stall. After SPIKE2_CALM s without a stall the
/  wait is 1/30 s again: what the longer wait has queued is dropped, the sound faded out and back
/  in around it
/-------------------------------------------------*/
/* (the FIFO, fifo, is declared with the machine's state above) */

static void spike2_snd_update(int num, INT16 **buffer, int length)
{
  static INT16 tmp[2 * 1024];
  const int rate = (int)(locals.audioRate ? locals.audioRate : SPIKE2_AUDIO_RATE);
  int i;
  (void)num;
  while (locals.running && fifo.count < SPIKE2_FIFO) {
    const int room = SPIKE2_FIFO - fifo.count, want = room > 1024 ? 1024 : room;
    const int n = (int)spike2_pinmame_audio(tmp, want);
    for (i = 0; i < n; i++) {
      const int at = (fifo.head + fifo.count + i) % SPIKE2_FIFO;
      fifo.s[2 * at] = tmp[2 * i];
      fifo.s[2 * at + 1] = tmp[2 * i + 1];
    }
    fifo.count += n;
    if (n < want) break;
  }
  /* the wait in frames at the stream's rate: 48 kHz until the game's own is known (spike2_vblank) */
  if (fifo.rate != rate) {
    fifo.rate = rate;
    fifo.mark = rate / 30;
  }
  /* no stall for a while: the shortest wait again, once the sound has faded out (below) */
  if (fifo.mark > rate / 30 && fifo.calm >= (unsigned)SPIKE2_CALM * (unsigned)rate) {
    fifo.mark = rate / 30;
    fifo.trim = 1;
    fifo.calm = 0;
  }
  if (!fifo.primed && fifo.count >= length + fifo.mark) {
    fifo.primed = 1;
    if (fifo.pending) { /* sound again soon after running dry: the machine had stalled */
      fifo.pending = fifo.grew = 0;
      fifo.stalls++;
      fifo.calm = 0;
    }
  }
  for (i = 0; i < length; i++) {
    fifo.calm++;
    if (fifo.trim && !fifo.fade) { /* faded out: drop what is queued beyond the wait, as priming leaves it */
      const int over = fifo.count - (length - i) - fifo.mark;
      if (over > 0) {
        fifo.head = (fifo.head + over) % SPIKE2_FIFO;
        fifo.count -= over;
      }
      fifo.trim = 0;
    }
    if (fifo.primed && fifo.count) {
      fifo.last[0] = fifo.s[2 * fifo.head];
      fifo.last[1] = fifo.s[2 * fifo.head + 1];
      fifo.head = (fifo.head + 1) % SPIKE2_FIFO;
      fifo.count--;
      if (fifo.trim) fifo.fade--;
      else if (fifo.fade < SPIKE2_FADE) fifo.fade++;
    } else {
      if (fifo.primed) { /* ran dry: wait for a longer mark, once the machine has started */
        fifo.primed = 0;
        fifo.dry++;
        fifo.pending = 1;
        fifo.gap = 0;
        if (locals.frames >= SPIKE2_SETTLE * 60 && fifo.mark < rate / 8) {
          fifo.mark += rate / 60;
          fifo.grew = 1;
        }
      }
      /* dry this long: the game's own silence, not a stall - the wait as it was */
      if (fifo.pending && ++fifo.gap >= (unsigned)rate / 2) {
        if (fifo.grew && fifo.mark > rate / 30) fifo.mark -= rate / 60;
        fifo.pending = fifo.grew = 0;
      }
      if (fifo.fade > 0) fifo.fade--;
    }
    buffer[0][i] = (INT16)(fifo.last[0] * fifo.fade / SPIKE2_FADE);
    buffer[1][i] = (INT16)(fifo.last[1] * fifo.fade / SPIKE2_FADE);
  }
}

static int spike2_sh_start(const struct MachineSound *msound)
{
  const char *names[] = { "Spike 2 Left", "Spike 2 Right" };
  const int vol[2] = { MIXER(100, MIXER_PAN_LEFT), MIXER(100, MIXER_PAN_RIGHT) };
  (void)msound;
  spike2_stream = stream_init_multi(2, names, vol, SPIKE2_AUDIO_RATE, 0, spike2_snd_update);
  return spike2_stream < 0;
}

static void spike2_sh_stop(void) { spike2_stream = -1; }

static struct CustomSound_interface spike2_sndInt = { spike2_sh_start, spike2_sh_stop, 0 };

/*-------------------------------------------------
/  start and stop
/-------------------------------------------------*/
/* names as the game's tables give them: Aerosmith's in capitals, Deadpool's in mixed case */
static int spike2_name_starts(const char *name, const char *upper)
{
  while (*upper && toupper((unsigned char)*name) == *upper) { name++; upper++; }
  return !*upper;
}

static int spike2_name_is(const char *name, const char *upper)
{
  return spike2_name_starts(name, upper) && strlen(name) == strlen(upper);
}

static int spike2_name_has(const char *name, const char *upper)
{
  for (; *name; name++) if (spike2_name_starts(name, upper)) return 1;
  return 0;
}

/* the lamp number of LED channel i, whose Light Reference number is number: the same, but the speaker
   lights' (node 7) where those are other lamps' too. Foo Fighters' are 220-288: its flashers are 220-233,
   the shooter lane's lights 235-237 and the LE's cabinet lights 240-527, so its speakers are 820-888 */
static int spike2_lamp_number(int i, int number)
{
  return number >= 1 && spike2_pinmame_led_board(i) == 7 ? number + spike2_game()->speakerShift : number;
}

static void spike2_map_outputs(void)
{
  int i, number, kind, cust = 0;
  const char *name;
  for (i = 0; i < SPIKE2_MAXCOILS; i++) locals.coilSol[i] = 0;
  for (i = 0; i <= CORE_MODOUT_SOL_MAX; i++) locals.coilOf[i] = -1;
  locals.flipCoil[0] = locals.flipCoil[1] = -1;
  for (i = 0; spike2_pinmame_coil(i, &number, &name); i++) {
    int sol;
    if (number < 0 || number >= SPIKE2_MAXCOILS) continue;
    if (number >= 1 && number <= 32) sol = number;
    else if (cust < SPIKE2_NCUSTSOLS) sol = SPIKE2_FIRSTCUSTSOL + cust++;
    else continue;
    locals.coilSol[number] = sol;
    locals.coilOf[sol] = number;
    if (spike2_name_is(name, "LEFT FLIPPER") || spike2_name_is(name, "LEFT FLIPPER POWER")) locals.flipCoil[0] = number;
    if (spike2_name_is(name, "RIGHT FLIPPER") || spike2_name_is(name, "RIGHT FLIPPER POWER")) locals.flipCoil[1] = number;
  }
  /* the core counts lamps in whole columns, up to the highest Light Reference number of the title */
  coreGlobals.nLamps = 8 * (CORE_CUSTLAMPCOL + core_gameData->hw.lampCol);
  locals.nLeds = 0;
  for (i = 0; i < SPIKE2_MAXMOTORLEDS; i++) locals.motorLed[i] = -1;
  for (i = 0; i < SPIKE2_MAXLEDS && spike2_pinmame_led(i, &number, &kind, &name); i++) {
    /* a motor, numbered apart from the lamps; one numbered as a lamp (Star Wars' fork ramp motor:
       enable, forward and backward at 191-193) is that lamp */
    const int motor = kind == SPIKE2_LED_MOTOR && number >= 1 && number < SPIKE2_MAXMOTORLEDS;
    if (motor) locals.motorLed[number] = i;
    number = spike2_lamp_number(i, number);
    /* only a board that answers lights a lamp: an optional board's LEDs may share the lamps'
       numbers (Batman 66's two toppers, nodes 12 and 13, both 208-218), and its level, always 0,
       would overwrite theirs */
    locals.ledLamp[i] = !motor && spike2_pinmame_led_fitted(i) && number >= 1 && number <= coreGlobals.nLamps ? number : 0;
    locals.nLeds = i + 1;
  }
  /* the channels that have one lamp number, linked in a ring (spike2_led_gives_way) */
  for (i = 0; i < (int)locals.nLeds; i++) {
    int j;
    locals.ledShares[i] = -1;
    if (!locals.ledLamp[i]) continue;
    for (j = (i + 1) % (int)locals.nLeds; j != i; j = (j + 1) % (int)locals.nLeds)
      if (locals.ledLamp[j] == locals.ledLamp[i]) { locals.ledShares[i] = j; break; }
  }
  /* through GAME ON (33) at least, so it is a physical output too */
  coreGlobals.nSolenoids = cust ? SPIKE2_FIRSTCUSTSOL - 1 + cust : SPIKE2_GAMEONSOL;
  coreGlobals.nGI = 0;
  /* the boards only report levels, which spike2_sync_switches_coils() and spike2_sync_io() write as
     the outputs' values: no integrator, and a table's output type leaves them alone */
  core_set_pwm_output_driver_value(CORE_MODOUT_LAMP0, coreGlobals.nLamps);
  core_set_pwm_output_driver_value(CORE_MODOUT_SOL0, coreGlobals.nSolenoids);
}

static void spike2_map_switches(void)
{
  static const char *service[4] = { "SERVICE BACK", "SERVICE MINUS", "SERVICE PLUS", "SERVICE SELECT" };
  int i, j, k, number, closed;
  const char *name;
  locals.nsw = 0;
  locals.nHiSw = 0;
  for (i = 0; i < 8; i++) locals.dipSw[i] = -1;
  for (i = 0; i < 4; i++) locals.serviceSw[i] = -1;
  for (i = 0; locals.nsw < 256 && spike2_pinmame_switch(i, &number, &closed, &name); i++) {
    if (number <= 0) continue; /* the boards' own, which no manual number reaches */
    locals.sw[locals.nsw] = number;
    locals.swState[locals.nsw] = (UINT8)closed;
    locals.nsw++;
    /* the numbers above 95, each once, in ascending order */
    if (number > 95 && locals.nHiSw < 32) {
      for (j = 0; j < locals.nHiSw && locals.hiSw[j] < number; j++) ;
      if (j == locals.nHiSw || locals.hiSw[j] != number) {
        for (k = locals.nHiSw; k > j; k--) locals.hiSw[k] = locals.hiSw[k - 1];
        locals.hiSw[j] = number;
        locals.nHiSw++;
      }
    }
    if (spike2_name_starts(name, "DIP ") && name[4] >= '1' && name[4] <= '8' && !name[5]) locals.dipSw[name[4] - '1'] = number;
    for (j = 0; j < 4; j++) if (spike2_name_is(name, service[j])) locals.serviceSw[j] = number;
  }
  /* what is closed at rest - the trough with its balls, the coin door interlock - starts closed in PinMAME too */
  for (i = 0; i < locals.nsw; i++) core_setSw(locals.sw[i], locals.swState[i]);
  for (i = 0; i < locals.nsw; i++) {
    locals.swM[i] = spike2_sw2m(locals.sw[i]) & 127;
    locals.swSeen[i] = spike2_swChanges[locals.swM[i]];
    locals.swAgain[i] = 0;
    locals.swWait[i] = 0;
  }
  core_swChangedHook = spike2_swChanged;
  locals.startSw = spike2_pinmame_find_switch("START BUTTON");
  locals.interlockSw = -1;
  for (i = 0; spike2_pinmame_switch(i, &number, &closed, &name); i++)
    if (spike2_name_has(name, "INTERLOCK")) locals.interlockSw = number;
}

/* The machine's devices as a table: PINMAME_DEVICES=<directory> in the environment writes
   <directory>/<set>.csv - kind, the number a table uses (Controller.Switch, the solenoid, the lamp,
   GetMech), the game's own number where it differs, the board address as the manual prints it ("8-DR-1"),
   the game's own name, details - in the order switches, coils, servos, motors, lamps. Written once the
   machine runs, and again each time the game has set up another of the motors its boards run, or the
   library has found which toy one moves (a few seconds in) */
static char spike2_devicesPath[1024];
static int spike2_devicesMotors = -1;
static UINT32 spike2_devicesMark; /* the motors as the list on disk has them (spike2_motors) */
static UINT8 spike2_devicesRest[1024]; /* each switch as the first list found it: at rest, before any play */

#define SPIKE2_DETAILS 512
typedef struct { int rank, order; char pinmame[16], number[16], address[16]; const char *name; char details[SPIKE2_DETAILS]; } spike2_device;

static int spike2_device_cmp(const void *a, const void *b)
{
  const spike2_device *x = (const spike2_device *)a, *y = (const spike2_device *)b;
  return x->rank != y->rank ? x->rank - y->rank : x->order - y->order;
}

static void spike2_csv(FILE *f, const char *s, int last)
{
  if (!strpbrk(s, ",\"\r\n")) fputs(s, f);
  else {
    fputc('"', f);
    for (; *s; s++) { if (*s == '"') fputc('"', f); fputc(*s, f); }
    fputc('"', f);
  }
  fputc(last ? '\n' : ',', f);
}

/* how many motors there are, and a sum of what each is: another once the game sets one up */
static int spike2_motors(UINT32 *mark)
{
  char about[SPIKE2_DETAILS];
  int n = 0;
  *mark = 2166136261u;
  while (spike2_pinmame_motor_info((unsigned)n, about, sizeof(about))) {
    const char *s;
    for (s = about; *s; s++) *mark = (*mark ^ (UINT8)*s) * 16777619u;
    n++;
  }
  return n;
}

static void spike2_device_note(spike2_device *r, const char *format, ...)
{
  size_t at = strlen(r->details);
  va_list args;
  if (at && at + 2 < sizeof(r->details)) { strcpy(r->details + at, "; "); at += 2; }
  va_start(args, format);
  vsnprintf(r->details + at, sizeof(r->details) - at, format, args);
  va_end(args);
}

static void spike2_write_devices(void)
{
  static const char *const rankKind[] = { "switch", "coil", "servo", "motor", "lamp" };
  spike2_device *d;
  static char about[64][SPIKE2_DETAILS];
  int n = 0, i, number, closed, kind, motors;
  const char *name;
  UINT32 mark;
  FILE *f;
  if (!spike2_devicesPath[0] || !locals.running) return;
  d = (spike2_device *)calloc(1024 + SPIKE2_MAXCOILS + 4 + SPIKE2_MAXLEDS + 64, sizeof(*d));
  if (!d) return;
  /* the motors the boards run themselves and the toys the library moves: mech 0 on, "<name>; <details>" */
  motors = spike2_motors(&mark);
  if (motors > 64) motors = 64;
  for (i = 0; i < motors; i++) {
    spike2_device *r = &d[n++];
    char *semi;
    spike2_pinmame_motor_info((unsigned)i, about[i], sizeof(about[i]));
    semi = strchr(about[i], ';');
    r->rank = 3; r->order = i; r->name = about[i];
    if (i < SPIKE2_MAXMOTORLEDS) snprintf(r->pinmame, sizeof(r->pinmame), "mech %d", i);
    else spike2_device_note(r, "past PinMAME's %d mechs", SPIKE2_MAXMOTORLEDS);
    if (semi) {
      *semi = 0;
      for (semi++; *semi == ' '; semi++) ;
      spike2_device_note(r, "%s", semi);
    }
  }
  /* switches: the ones with a manual number are PinMAME's by that number */
  for (i = 0; i < 1024 && spike2_pinmame_switch(i, &number, &closed, &name); i++) {
    spike2_device *r = &d[n++];
    if (spike2_devicesMotors < 0) spike2_devicesRest[i] = (UINT8)closed;
    closed = spike2_devicesRest[i];
    r->rank = 0; r->name = name;
    spike2_pinmame_switch_address(i, r->address, sizeof(r->address));
    if (number > 0 && spike2_sw2m(number) != 127) {
      snprintf(r->pinmame, sizeof(r->pinmame), "%d", number);
      r->order = number;
      snprintf(r->details, sizeof(r->details), "%s", closed ? "closed at rest" : "");
    } else {
      r->order = 100000 + i;
      snprintf(r->details, sizeof(r->details), number > 0 ? "more than 32 numbers above 95: PinMAME has no room for it" :
               "the board's own input (no manual number): not a PinMAME switch");
    }
  }
  /* coils by their solenoid; a servo's or a motor's level is its setpoint or its drive */
  for (i = 0; spike2_pinmame_coil(i, &number, &name); i++) {
    spike2_device *r = &d[n++];
    const int sol = number >= 1 && number < SPIKE2_MAXCOILS ? locals.coilSol[number] : 0;
    const int toy = spike2_pinmame_coil_motor(i);
    spike2_pinmame_coil_address(i, r->address, sizeof(r->address));
    r->rank = spike2_name_has(name, "SERVO") ? 2 : spike2_name_has(name, "MOTOR") ? 3 : 1;
    r->name = name;
    r->order = (r->rank == 3 ? 1000 : 0) + (sol ? sol : 100000 + i);
    if (sol) snprintf(r->pinmame, sizeof(r->pinmame), "%d", sol);
    if (!sol || sol != number) snprintf(r->number, sizeof(r->number), "%d", number);
    if (!sol) snprintf(r->details, sizeof(r->details), number < 1 ? "no Driver Reference number: PinMAME has one level for all such coils, not this one's" :
                       number >= SPIKE2_MAXCOILS ? "a Driver Reference number past PinMAME's coils" : "no solenoid left for it");
    else if (number == locals.flipCoil[0]) snprintf(r->details, sizeof(r->details), "the left flipper: also solenoid 48, fired by the board when the button closes");
    else if (number == locals.flipCoil[1]) snprintf(r->details, sizeof(r->details), "the right flipper: also solenoid 46, fired by the board when the button closes");
    else if (r->rank == 2) snprintf(r->details, sizeof(r->details), "a servo: the solenoid's level (0-1) is its setpoint");
    else if (r->rank == 3) snprintf(r->details, sizeof(r->details), "the solenoid's level (0-1) is its drive");
    if (toy >= 0 && toy < motors) spike2_device_note(r, "it drives %s: the library moves that, and mech %d is its place", about[toy], toy);
  }
  {
    spike2_device *r = &d[n++];
    r->rank = 1; r->order = SPIKE2_GAMEONSOL; r->name = "GAME ON";
    snprintf(r->pinmame, sizeof(r->pinmame), "%d", SPIKE2_GAMEONSOL);
    snprintf(r->details, sizeof(r->details), "not a coil: on while the flippers' rules are on (off between balls, at a tilt, after the game)");
  }
  /* LED channels: the lamps by their Light Reference number, a motor an LED channel drives by its
     Motor Reference number (as spike2_map_outputs) */
  for (i = 0; i < SPIKE2_MAXLEDS && spike2_pinmame_led(i, &number, &kind, &name); i++) {
    spike2_device *r = &d[n++];
    const int motor = kind == SPIKE2_LED_MOTOR && number >= 1 && number < SPIKE2_MAXMOTORLEDS;
    const int toy = spike2_pinmame_led_motor(i);
    r->name = name;
    spike2_pinmame_led_address(i, r->address, sizeof(r->address));
    if (motor) {
      r->rank = 3; r->order = number >= motors ? number : 200000 + number;
      snprintf(r->number, sizeof(r->number), "%d", number);
      if (number >= motors) {
        snprintf(r->pinmame, sizeof(r->pinmame), "mech %d", number);
        snprintf(r->details, sizeof(r->details), "an LED channel drives it (its Motor Reference number): the mech is its level, 0-255");
      } else
        snprintf(r->details, sizeof(r->details), "an LED channel drives it (Motor Reference %d), but mech %d is %s", number, number, about[number]);
    } else {
      r->rank = 4;
      r->order = locals.ledLamp[i] ? locals.ledLamp[i] * 4 + (i & 3) : 1000000 + i;
      if (locals.ledLamp[i]) {
        snprintf(r->pinmame, sizeof(r->pinmame), "%d", locals.ledLamp[i]);
        if (locals.ledLamp[i] != number) snprintf(r->number, sizeof(r->number), "%d", number);
      } else {
        snprintf(r->number, sizeof(r->number), "%d", number);
        snprintf(r->details, sizeof(r->details), "%s", !spike2_pinmame_led_fitted(i) ? "an optional board's, not fitted: dark" :
                 number < 1 ? "no Light Reference number: not a PinMAME lamp" : "past the lamps PinMAME counts");
      }
      if (kind & SPIKE2_LED_MOTOR) spike2_device_note(r, "a motor's drive line");
      if (locals.ledLamp[i] && spike2_led_gives_way(i))
        spike2_device_note(r, "a board motor's drive line: lamp %d shows the light that has its number too", locals.ledLamp[i]);
    }
    if (toy >= 0 && toy < motors) spike2_device_note(r, "it drives %s: the library moves that, and mech %d is its place", about[toy], toy);
  }
  qsort(d, (size_t)n, sizeof(*d), spike2_device_cmp);
  /* two devices on one number (a motor's drive line on lamp 1, say): each names the other */
  for (i = 0; i < n; i++) {
    int j;
    if (!d[i].pinmame[0]) continue;
    for (j = 0; j < n; j++) {
      const int lamp = d[i].rank == 4, sw = d[i].rank == 0;
      if (j == i || strcmp(d[i].pinmame, d[j].pinmame) || (d[j].rank == 4) != lamp || (d[j].rank == 0) != sw) continue;
      spike2_device_note(&d[i], "shares %s%s with %s", lamp ? "lamp " : sw ? "switch " : d[i].pinmame[0] == 'm' ? "" : "solenoid ",
                         d[i].pinmame, d[j].name ? d[j].name : "");
    }
  }
  f = fopen(spike2_devicesPath, "wb");
  if (!f) {
    char line[1200];
    snprintf(line, sizeof(line), "devices: cannot write %s (no such folder, or the file is open in another program)", spike2_devicesPath);
    spike2_log(line);
  } else {
    fputs("kind,pinmame,number,address,name,details\n", f);
    for (i = 0; i < n; i++) {
      spike2_csv(f, rankKind[d[i].rank], 0);
      spike2_csv(f, d[i].pinmame, 0);
      spike2_csv(f, d[i].number, 0);
      spike2_csv(f, d[i].address, 0);
      spike2_csv(f, d[i].name ? d[i].name : "", 0);
      spike2_csv(f, d[i].details, 1);
    }
    fclose(f);
    {
      char line[1200];
      snprintf(line, sizeof(line), "devices: %d written to %s (%d motors)", n, spike2_devicesPath, motors);
      spike2_log(line);
    }
  }
  spike2_devicesMotors = motors;
  spike2_devicesMark = mark;
  free(d);
}

/* once a second: the list again when the game has set up another motor, or one's toy is known */
static void spike2_devices_again(void)
{
  UINT32 mark;
  if (!spike2_devicesPath[0]) return;
  spike2_motors(&mark);
  if (mark != spike2_devicesMark) spike2_write_devices();
}

static void spike2_devices_start(void)
{
  const char *dir = getenv("PINMAME_DEVICES");
  spike2_devicesPath[0] = 0;
  spike2_devicesMotors = -1;
  if (!dir || !*dir) return;
  snprintf(spike2_devicesPath, sizeof(spike2_devicesPath), "%s/%s.csv", dir, Machine->gamedrv->name);
  spike2_write_devices();
}

/* The ROM set on PinMAME's ROM path, where PinMAME's loader looks: the folder <set>/, else <set>.zip.
   Its small files are ROMs, loaded above; the subsystem maps the rest from it - clips, scenes and
   image.bin, gigabytes the game reads as it goes - so the machine starts in seconds. A clone whose
   ROM list is its parent's (Batman 66's SLE, bm66_114s: the LE's card, another model) has the
   parent's card: without files of its own it plays from the parent's, as the loader found its ROMs */
static int spike2_find_set_named(const char *set, char *path, int size)
{
  char zip[64];
  int i, n = osd_get_path_count(FILETYPE_ROM);
  snprintf(zip, sizeof(zip), "%s.zip", set);
  for (i = 0; i < n; i++) {
    if (osd_get_path_info(FILETYPE_ROM, i, set) == PATH_IS_DIRECTORY && !osd_get_full_path(FILETYPE_ROM, i, set, path, size)) return 1;
    if (osd_get_path_info(FILETYPE_ROM, i, zip) == PATH_IS_FILE && !osd_get_full_path(FILETYPE_ROM, i, zip, path, size)) return 1;
  }
  return 0;
}

static int spike2_find_set(char *path, int size)
{
  const struct GameDriver *parent = Machine->gamedrv->clone_of;
  if (spike2_find_set_named(Machine->gamedrv->name, path, size)) return 1;
  return parent && !(parent->flags & NOT_A_DRIVER) && parent->rom == Machine->gamedrv->rom
      && spike2_find_set_named(parent->name, path, size);
}

/* The game's memory, for libpinmame's memory maps and PinmameReadMainCPUMemory: the game program's
   variables are in the subsystem's memory, not CPU 0's (core_readMemoryHook) */
static int spike2_readMemory(UINT32 address, UINT8 *buffer, int size)
{
  return size > 0 ? (int)spike2_pinmame_read_memory(address, buffer, (unsigned)size) : 0;
}

/* The manual's coil numbers of a parent set, by name, for its clones (older versions) whose program
   has no table of them - the older SDK's: Stranger Things 1.12.0's device table has numbers of its
   own, not 1.13's, Batman 66 1.13.0's are all 0. Such a clone's coils take the parent's numbers by
   name (spike2_pinmame_set_coil_numbers), so a table made for the parent runs it; a program with
   the table keeps its own. Each parent's, from its own device table:
   scripts/spike2/coil_numbers.py <spike2boot> <the parent's set> <game folder> [<clone's set>] */
static const spike2_coil_number spike2_coils_stle_113h[] = {
  { "Trough", 1 }, { "Auto Plunger", 2 }, { "Left Flipper", 3 }, { "Right Flipper", 4 },
  { "Left Slingshot", 5 }, { "Right Slingshot", 6 }, { "Shaker Motor", 7 }, { "Left Down Post", 9 },
  { "Left Eject", 11 }, { "Left Pop Bumper", 13 }, { "Right Pop Bumper", 14 },
  { "Telekinesis Lock (x2)", 16 }, { "Left Ramp Diverter", 17 }, { "Left Ramp Up Post", 19 },
  { "Center 4 Bank Drop Reset", 21 }, { "Center 4 Bank Drop Trip", 22 }, { "Demogorgon", 25 },
  { "Coin Meter", 33 }, { "Ticket Meter", 34 }, { "Ticket Dispenser", 35 }
};
/* Iron Maiden 1.18.0's, LE and Pro, for the Beastie Boys MOD on 1.16.0 (beastie_116h, beastie_116) */
static const spike2_coil_number spike2_coils_iron_118h[] = {
  { "Trough", 1 }, { "Auto Plunger", 2 }, { "Left Flipper", 3 }, { "Right Flipper", 4 },
  { "Left Slingshot", 5 }, { "Right Slingshot", 6 }, { "Shaker Motor", 7 },
  { "Up Left Flipper", 8 }, { "Up Right Flipper", 9 }, { "3-Bank Drop Reset", 10 },
  { "Left Pop Bumper", 11 }, { "Right Pop Bumper", 12 }, { "Up Post Right", 13 },
  { "Up Post Left", 14 }, { "Up/Down Ramp", 15 }, { "Tomb Lock Gate", 16 }, { "Top Eject", 18 },
  { "Bottom Pop Bumper", 19 }, { "Up/Down Ramp Release", 20 }, { "Coin Meter", 33 },
  { "Ticket Meter", 34 }, { "Ticket Dispenser", 35 }
};
static const spike2_coil_number spike2_coils_iron_118[] = {
  { "Trough", 1 }, { "Auto Plunger", 2 }, { "Left Flipper", 3 }, { "Right Flipper", 4 },
  { "Left Slingshot", 5 }, { "Right Slingshot", 6 }, { "Shaker Motor", 7 },
  { "Up Left Flipper", 8 }, { "Up Right Flipper", 9 }, { "3-Bank Drop Reset", 10 },
  { "Left Pop Bumper", 11 }, { "Right Pop Bumper", 12 }, { "Up Post Right", 13 },
  { "Up Post Left", 14 }, { "Bottom Pop Bumper", 19 }, { "Coin Meter", 33 }, { "Ticket Meter", 34 },
  { "Ticket Dispenser", 35 }
};
static const spike2_coil_number spike2_coils_bm66_114h[] = {
  { "Trough", 1 }, { "Auto Plunger", 2 }, { "Left Flipper", 3 }, { "Right Flipper", 4 },
  { "Left Slingshot", 5 }, { "Right Slingshot", 6 }, { "Shaker Motor", 7 }, { "Top Eject", 10 },
  { "Penguin VUK", 11 }, { "Left Pop Bumper", 14 }, { "Right Pop Bumper", 15 },
  { "Bottom Pop Bumper", 16 }, { "Diverter Power", 18 }, { "Magnet", 20 },
  { "Turntable Lock Release", 21 }, { "Control Gate", 22 }, { "Coin Meter", 33 },
  { "Ticket Meter", 34 }, { "Ticket Dispenser", 35 }
};
static const spike2_coil_number spike2_coils_jpark_116h[] = {
  { "Trough", 1 }, { "Auto Plunger", 2 }, { "Left Flipper", 3 }, { "Right Flipper", 4 },
  { "Left Slingshot", 5 }, { "Right Slingshot", 6 }, { "Shaker Motor", 7 },
  { "Up Post-L Return Lane", 8 }, { "Up Right Flipper", 9 }, { "Left Pop Bumper", 11 },
  { "Right Pop Bumper", 12 }, { "Top Pop Bumper", 13 }, { "Up Post-Top", 14 },
  { "Up Post-Control Room", 15 }, { "Lock-Raptor Pit", 16 }, { "Motor-Raptor Pit", 17 },
  { "T-Rex Magnet-Mouth", 19 }, { "T-Rex Jaw", 20 }, { "Coin Meter", 33 }, { "Ticket Meter", 34 },
  { "Ticket Dispenser", 35 }
};
static const struct { const char *parent; const spike2_coil_number *coils; unsigned count; } spike2_coilNumbers[] = {
  { "stle_113h", spike2_coils_stle_113h, sizeof(spike2_coils_stle_113h) / sizeof(spike2_coils_stle_113h[0]) },
  { "iron_118h", spike2_coils_iron_118h, sizeof(spike2_coils_iron_118h) / sizeof(spike2_coils_iron_118h[0]) },
  { "iron_118", spike2_coils_iron_118, sizeof(spike2_coils_iron_118) / sizeof(spike2_coils_iron_118[0]) },
  { "bm66_114h", spike2_coils_bm66_114h, sizeof(spike2_coils_bm66_114h) / sizeof(spike2_coils_bm66_114h[0]) },
  { "jpark_116h", spike2_coils_jpark_116h, sizeof(spike2_coils_jpark_116h) / sizeof(spike2_coils_jpark_116h[0]) },
};

/* a clone's parent's coil numbers by name, for a program with none (above). A custom set can bring its own */
static void spike2_parent_coil_numbers(void)
{
  const struct GameDriver *parent = Machine->gamedrv->clone_of;
  unsigned i;
  spike2_pinmame_set_coil_numbers(NULL, 0);
#ifdef LIBPINMAME
  {
    const customs_coil *own;
    const int n = customs_coils(Machine->gamedrv->name, &own);
    spike2_coil_number numbers[128];
    for (i = 0; (int)i < n && i < sizeof(numbers) / sizeof(numbers[0]); i++) {
      numbers[i].name = own[i].name;
      numbers[i].number = own[i].number;
    }
    if (n > 0) {
      spike2_pinmame_set_coil_numbers(numbers, i);
      return;
    }
  }
#endif
  if (!parent || (parent->flags & NOT_A_DRIVER)) return;
  for (i = 0; i < sizeof(spike2_coilNumbers) / sizeof(spike2_coilNumbers[0]); i++)
    if (!strcmp(spike2_coilNumbers[i].parent, parent->name))
      spike2_pinmame_set_coil_numbers(spike2_coilNumbers[i].coils, spike2_coilNumbers[i].count);
}

static MACHINE_INIT(spike2)
{
  static spike2_file files[SPIKE2_MAXFILES];
  static char set[1024];
  unsigned count = 0;
  const struct RomModule *region, *rom;
  char error[256];

  memset(&locals, 0, sizeof(locals));
  memset(&fifo, 0, sizeof(fifo));
  locals.startSw = -1;
  locals.interlockSw = -1;

  /* the machine's small files, which PinMAME loaded as ROMs into the user regions */
  for (region = rom_first_region(Machine->gamedrv); region; region = rom_next_region(region)) {
    const int type = ROMREGION_GETTYPE(region);
    if (type < REGION_USER1 || type > REGION_USER8) continue;
    for (rom = rom_first_file(region); rom && count < SPIKE2_MAXFILES; rom = rom_next_file(rom)) {
      /* a ROM's name is its path: below the game folder (assets/lcd/...), where the subsystem
         puts it under /games/<folder>, or on the root partition under root/ (root/lib/libc.so.6) */
      const char *name = ROM_GETNAME(rom);
      files[count].path = strncmp(name, "root/", 5) ? NULL : name + 4;
      files[count].name = name;
      files[count].data = memory_region(type) + ROM_GETOFFSET(rom);
      files[count].size = ROM_GETLENGTH(rom);
      count++;
    }
  }
  spike2_pinmame_set_log(spike2_log);
  spike2_pinmame_set_lcd((unsigned)spike2_game()->lcdWidth, (unsigned)spike2_game()->lcdHeight);
  spike2_pinmame_set_mini((unsigned)spike2_game()->miniWidth, (unsigned)spike2_game()->miniHeight);
  if (!spike2_find_set(set, sizeof(set))) {
    usrintf_showmessage_secs(30, "Spike 2: the set %s (folder or zip) is not on the ROM path", Machine->gamedrv->name);
    spike2_log("the set (folder or zip) is not on the ROM path");
    return;
  }
  spike2_log(set);
  {
    /* Villain Vision's stills: the folder <set>_tv beside the set (zip or folder) */
    static char tv[1024 + 8];
    size_t n = strlen(set);
    if (n > 4 && !strcmp(set + n - 4, ".zip")) n -= 4;
    snprintf(tv, sizeof(tv), "%.*s_tv", (int)n, set);
    spike2_pinmame_set_tv(tv, (unsigned)spike2_game()->tvWidth, (unsigned)spike2_game()->tvHeight);
    if (spike2_game()->tvWidth) spike2_log(tv);
  }
  spike2_pinmame_set_model(spike2_game()->model);
  spike2_parent_coil_numbers();
  /* the LCD's clips decoded ahead on threads of their own; the game sees the same either way, but a run that is
     recorded or played back does without them */
  spike2_pinmame_set_video_ahead(options.record || options.playback ? 0 : 2);
  {
    /* the blocks translated in earlier runs, kept beside the NVRAM as <set>.jit, to translate ahead */
    char name[64];
    mame_file *file;
    spike2_pinmame_set_blocks(NULL, 0);
    snprintf(name, sizeof(name), "%s.jit", Machine->gamedrv->name);
    file = mame_fopen(name, 0, FILETYPE_NVRAM, 0);
    if (file) {
      const UINT64 size = mame_fsize(file);
      UINT8 *block = size && size < (128u << 20) ? (UINT8 *)malloc((size_t)size) : NULL;
      if (block) {
        spike2_pinmame_set_blocks(block, (unsigned)mame_fread(file, block, (size_t)size));
        locals.jitOpen = 1;
      }
      free(block);
      mame_fclose(file);
    }
  }
  if (!spike2_pinmame_start(spike2_game()->folder, spike2_game()->boards, files, count, set, nvBlock, nvSize, error, sizeof(error))) {
    locals.jitOpen = 0;
    usrintf_showmessage_secs(30, "Spike 2: the game program does not start: %s", error);
    return;
  }
  /* a list the machine took is kept aside while it is translated ahead (see spike2_save_blocks()) */
  if (locals.jitOpen) {
    locals.jitOpen = spike2_pinmame_blocks(NULL, 0) != 0;
    if (locals.jitOpen) spike2_save_blocks(1);
  }
  locals.running = 1;
  core_readMemoryHook = spike2_readMemory;
  spike2_map_switches();
  spike2_map_outputs();
  spike2_devices_start();
  locals.start = osd_cycles();
  spike2_pinmame_work(&locals.lastRun, &locals.lastPictures);
  spike2_log("the machine runs");
}

static MACHINE_STOP(spike2)
{
  if (locals.running) {
    /* switched off like the machine: the game commits what it keeps in memory (settings, audits,
       high scores) to its NVRAM files when the power fails, and only then is the block complete */
    spike2_pinmame_power_down(5000);
    /* the NVRAM handler saves after the machine is gone: take its block now */
    {
      const unsigned size = spike2_pinmame_nvram(NULL, 0);
      UINT8 *block = (UINT8 *)malloc(size ? size : 1);
      if (block && spike2_pinmame_nvram(block, size) == size) {
        free(nvBlock);
        nvBlock = block;
        nvSize = size;
      } else
        free(block);
    }
    spike2_save_blocks(0);
  }
  locals.jitOpen = 0;
  locals.running = 0;
  core_swChangedHook = NULL;
  spike2_pinmame_stop();
  core_readMemoryHook = NULL; /* after the stop: a read meanwhile finds no machine and gets nothing */
}

/* The list of blocks translated in earlier runs (spike2_pinmame_blocks()), beside the NVRAM as <set>.jit. While a
   list read at the start is translated ahead the file is left empty (empty = 1), so that a list which stops the
   machine there is not used again: it is written back once those passes are over, and at the stop. Nothing is
   written when there is no list (translating ahead is off) */
static void spike2_save_blocks(int empty)
{
  char name[64];
  mame_file *file;
  const unsigned size = empty ? 0 : spike2_pinmame_blocks(NULL, 0);
  UINT8 *block = size ? (UINT8 *)malloc(size) : NULL;
  if (!empty && (!block || spike2_pinmame_blocks(block, size) != size)) {
    free(block);
    return;
  }
  snprintf(name, sizeof(name), "%s.jit", Machine->gamedrv->name);
  file = mame_fopen(name, 0, FILETYPE_NVRAM, 1);
  if (file) {
    if (size) mame_fwrite(file, block, size);
    mame_fclose(file);
  }
  free(block);
}

/* The block is the machine's own (see spike2_linux::nvram()) and its size changes as the game
   writes, so it is saved as it is rather than through core_nvram()'s fixed sizes */
static NVRAM_HANDLER(spike2)
{
  if (read_or_write) {
    if (file && nvBlock && nvSize) mame_fwrite(file, nvBlock, nvSize);
    return;
  }
  free(nvBlock);
  nvBlock = NULL;
  nvSize = 0;
  if (file) {
    const UINT64 size = mame_fsize(file);
    if (size && size < (64u << 20) && (nvBlock = (UINT8 *)malloc((size_t)size)) != NULL)
      nvSize = mame_fread(file, nvBlock, (size_t)size);
  }
}

MACHINE_DRIVER_START(spike2)
  MDRV_IMPORT_FROM(PinMAME)
  MDRV_CORE_INIT_RESET_STOP(spike2, NULL, spike2)
  MDRV_CPU_ADD_TAG("mcpu", SPIKE2, SPIKE2_CPU_HZ)
  MDRV_CPU_MEMORY(spike2_readmem, spike2_writemem)
  MDRV_CPU_VBLANK_INT(spike2_vblank, 1)
  MDRV_CPU_PERIODIC_INT(spike2_io, SPIKE2_IO_HZ)
  MDRV_NVRAM_HANDLER(spike2)
  MDRV_SWITCH_UPDATE(spike2)
  MDRV_SWITCH_CONV(spike2_sw2m, spike2_m2sw)
  MDRV_LAMP_CONV(spike2_lamp2m, spike2_m2lamp)
  MDRV_SOUND_ADD(CUSTOM, spike2_sndInt)
  MDRV_SOUND_ATTRIBUTES(SOUND_SUPPORTS_STEREO)
  MDRV_SCREEN_SIZE(SPIKE2_LCD_WIDTH, SPIKE2_LCD_HEIGHT)
  MDRV_VISIBLE_AREA(0, SPIKE2_LCD_WIDTH - 1, 0, SPIKE2_LCD_HEIGHT - 1)
  MDRV_VIDEO_ATTRIBUTES(VIDEO_TYPE_RASTER | VIDEO_RGB_DIRECT | VIDEO_NEEDS_6BITS_PER_GUN) /* 32-bit colour, as the display's */
MACHINE_DRIVER_END

/* the same with Star Wars' playfield mini LCD below the LCD */
MACHINE_DRIVER_START(spike2_mini)
  MDRV_IMPORT_FROM(spike2)
  MDRV_SCREEN_SIZE(SPIKE2_LCD_WIDTH, SPIKE2_LCD_HEIGHT + SPIKE2_MINI_HEIGHT)
  MDRV_VISIBLE_AREA(0, SPIKE2_LCD_WIDTH - 1, 0, SPIKE2_LCD_HEIGHT + SPIKE2_MINI_HEIGHT - 1)
MACHINE_DRIVER_END

/* the same with Stranger Things LE's projector below the LCD */
MACHINE_DRIVER_START(spike2_projector)
  MDRV_IMPORT_FROM(spike2)
  MDRV_SCREEN_SIZE(SPIKE2_LCD_WIDTH, SPIKE2_LCD_HEIGHT + SPIKE2_PROJECTOR_HEIGHT)
  MDRV_VISIBLE_AREA(0, SPIKE2_LCD_WIDTH - 1, 0, SPIKE2_LCD_HEIGHT + SPIKE2_PROJECTOR_HEIGHT - 1)
MACHINE_DRIVER_END

/* the same with the screen in The Mandalorian's topper below the LCD */
MACHINE_DRIVER_START(spike2_topper)
  MDRV_IMPORT_FROM(spike2)
  MDRV_SCREEN_SIZE(SPIKE2_LCD_WIDTH, SPIKE2_LCD_HEIGHT + SPIKE2_TOPPER_HEIGHT)
  MDRV_VISIBLE_AREA(0, SPIKE2_LCD_WIDTH - 1, 0, SPIKE2_LCD_HEIGHT + SPIKE2_TOPPER_HEIGHT - 1)
MACHINE_DRIVER_END

/* the same with Batman 66's Villain Vision below the LCD */
MACHINE_DRIVER_START(spike2_tv)
  MDRV_IMPORT_FROM(spike2)
  MDRV_SCREEN_SIZE(SPIKE2_LCD_WIDTH, SPIKE2_LCD_HEIGHT + SPIKE2_TV_HEIGHT)
  MDRV_VISIBLE_AREA(0, SPIKE2_LCD_WIDTH - 1, 0, SPIKE2_LCD_HEIGHT + SPIKE2_TV_HEIGHT - 1)
MACHINE_DRIVER_END

/* the same with James Bond 60th's 800x480 playfield LCD */
MACHINE_DRIVER_START(spike2_800)
  MDRV_IMPORT_FROM(spike2)
  MDRV_SCREEN_SIZE(800, 480)
  MDRV_VISIBLE_AREA(0, 799, 0, 479)
MACHINE_DRIVER_END

/*-------------------------------------------------
/  the games
/-------------------------------------------------*/
#define SPIKE2_INPUT_PORTS(name) \
  INPUT_PORTS_START(name) \
    CORE_PORTS \
    SPIKE2_COMPORTS \
  INPUT_PORTS_END

/* lamps: the title's highest Light Reference number - the lamps take the 8 standard lamp columns
   and as many custom ones as they need; flippers: FLIP_L, with FLIP_UL/FLIP_UR for upper ones;
   switches: SPIKE2_SWITCHES(...) with the manual's numbers */
#define SPIKE2_LAMPCOLS(lamps) (((lamps) + 7) / 8 > CORE_CUSTLAMPCOL ? ((lamps) + 7) / 8 - CORE_CUSTLAMPCOL : 0)
#define SPIKE2_CORE(lamps, flippers, lcd) \
  { GEN_SPIKE2, lcd, \
    { FLIP_SW(flippers) | FLIP_SOL(FLIP_L), 4, SPIKE2_LAMPCOLS(lamps), SPIKE2_NCUSTSOLS, 0, 0, 0, 0, spike2_getSol, NULL, spike2_getMech } }
#define SPIKE2_INIT_LCD(name, folder, lamps, flippers, switches, boards, lcd, width, height) \
  SPIKE2_INPUT_PORTS(name) \
  static spike2_tGameData name##GameData = { SPIKE2_CORE(lamps, flippers, lcd), folder, switches, boards, width, height }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }
/* SPIKE2_INIT(name, folder, lamps, flippers, switches, boards): not passed on to SPIKE2_INIT_LCD,
   where the switches' braces, expanded, would be split at their commas (gcc) */
#define SPIKE2_INIT(name, folder, lamps, flippers, ...) \
  SPIKE2_INPUT_PORTS(name) \
  static spike2_tGameData name##GameData = { SPIKE2_CORE(lamps, flippers, spike2_lcd), folder, __VA_ARGS__, SPIKE2_LCD_WIDTH, SPIKE2_LCD_HEIGHT }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }

/* the same for a title whose speaker lights' numbers are other lamps' too: shift is added to them */
#define SPIKE2_INIT_SPEAKERS(name, folder, lamps, flippers, shift, ...) \
  SPIKE2_INPUT_PORTS(name) \
  static spike2_tGameData name##GameData = { SPIKE2_CORE(lamps, flippers, spike2_lcd), folder, __VA_ARGS__, SPIKE2_LCD_WIDTH, SPIKE2_LCD_HEIGHT, 0, 0, 0, 0, NULL, shift }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }

/* the same for a title with a projector on the board's display 2 */
#define SPIKE2_INIT_PROJECTOR(name, folder, lamps, flippers, ...) \
  SPIKE2_INPUT_PORTS(name) \
  static spike2_tGameData name##GameData = { SPIKE2_CORE(lamps, flippers, spike2_lcd_projector), folder, __VA_ARGS__, SPIKE2_LCD_WIDTH, SPIKE2_LCD_HEIGHT, SPIKE2_PROJECTOR_WIDTH, SPIKE2_PROJECTOR_HEIGHT }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }

/* the same for a title with an 800x480 display on the board's HDMI output (Venom) */
#define SPIKE2_INIT_HDMI800(name, folder, lamps, flippers, ...) \
  SPIKE2_INPUT_PORTS(name) \
  static spike2_tGameData name##GameData = { SPIKE2_CORE(lamps, flippers, spike2_lcd_hdmi800), folder, __VA_ARGS__, SPIKE2_LCD_WIDTH, SPIKE2_LCD_HEIGHT, SPIKE2_HDMI800_WIDTH, SPIKE2_HDMI800_HEIGHT }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }

/* the same for a title whose topper has a 1280x800 screen on the board's HDMI output (The Mandalorian) */
#define SPIKE2_INIT_TOPPER(name, folder, lamps, flippers, ...) \
  SPIKE2_INPUT_PORTS(name) \
  static spike2_tGameData name##GameData = { SPIKE2_CORE(lamps, flippers, spike2_lcd_topper), folder, __VA_ARGS__, SPIKE2_LCD_WIDTH, SPIKE2_LCD_HEIGHT, SPIKE2_TOPPER_WIDTH, SPIKE2_TOPPER_HEIGHT }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }

/* the same for a title with Villain Vision (an lcdnode's stills) as display 1, and the model its
   cabinet record names */
#define SPIKE2_INIT_TV(name, folder, model, lamps, flippers, ...) \
  SPIKE2_INPUT_PORTS(name) \
  static spike2_tGameData name##GameData = { SPIKE2_CORE(lamps, flippers, spike2_lcd_tv), folder, __VA_ARGS__, SPIKE2_LCD_WIDTH, SPIKE2_LCD_HEIGHT, 0, 0, SPIKE2_TV_WIDTH, SPIKE2_TV_HEIGHT, model }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }

/*-------------------------------------------------------------------
/ Aerosmith (Stern, 2017) - Limited Edition
/ The first Spike 2 title. An upper left flipper on its own button leaf (13, EOS 14; coil 8);
/ six coin switches (76-80, 82: the keys reach the first four). The set is the game folder and the
/ root partition's files the game needs (scripts/spike2/make_romset.py), 5.2 GB in 1322 files,
/ each under its own path: aero_115h.zip (ZIP64, stored) or the folder aero_115h/. The ROMs are its
/ 42 small files; the subsystem maps the rest from the set. The topper (node 12, optional) is
/ fitted: lamps 165-179 its left wing, 180-194 the right, 195-209 the logo (RGB)
/-------------------------------------------------------------------*/
SPIKE2_INIT(aero, "aerosmith_le", 209, FLIP_L | FLIP_UL, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 0, 14, 0, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(12))
ROM_START(aero_115h)
  ROM_REGION(0x00ddf000, REGION_USER1, 0)
    ROM_LOAD("coil4node-LPC1112_101-1_19_0.hex", 0x00000000, 0x00008784, CRC(39f0d8f2) SHA1(1bc100ffd72994c08553f0cc902b5e060f8415ff))
    ROM_LOAD("coil4node-LPC1112_201-1_19_0.hex", 0x00009000, 0x00008784, CRC(d29cfbef) SHA1(204163b4be9c05511cd0ad8172d645d5b50c5726))
    ROM_LOAD("coil4node-LPC1313-1_19_0.hex", 0x00012000, 0x0000f839, CRC(2ed6dade) SHA1(fb643126cca1193594027c04dc10f000a5bc8df4))
    ROM_LOAD("conagent", 0x00022000, 0x0003ccac, CRC(5cc1bfe6) SHA1(00baf17cb8996953d22cf2bfb89d25508230c589))
    ROM_LOAD("game", 0x0005f000, 0x005ced84, CRC(f646228c) SHA1(1be5fbb9cf15af2f7f780ba289e44da85569688c))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_19_0.hex", 0x0062e000, 0x00009e0c, CRC(22e7fad7) SHA1(b384f8d7f11cd053b8e5362cc7a7a012cdbc2d80))
    ROM_LOAD("hdminode-LPC1313-1_19_0.hex", 0x00638000, 0x0000b494, CRC(1bcf282e) SHA1(626afd979339e58a87cac372f12962af24057fa4))
    ROM_LOAD("lcdnode-LPC1113_302-1_19_0.hex", 0x00644000, 0x0000bfe5, CRC(f040bb5a) SHA1(4b37f4b013858e20a761f241395c5eadac977cf6))
    ROM_LOAD("magsensornode-LPC812-1_19_0.hex", 0x00650000, 0x00008784, CRC(24ef1be4) SHA1(b955df2618897e067bf8ef0588f4071efdc6bfb6))
    ROM_LOAD("node4-LPC1124_303-1_19_0.hex", 0x00659000, 0x00009e0c, CRC(6629fcb8) SHA1(107e22cd606c87d7f1b58abd7669ab6aec40e25e))
    ROM_LOAD("node4-LPC812-1_19_0.hex", 0x00663000, 0x00008784, CRC(c7c43677) SHA1(89f1e6c5c35bf67a58d6e200212c978a5fa3aaf9))
    ROM_LOAD("pinnode-LPC1112_101-1_19_0.hex", 0x0066c000, 0x00008784, CRC(2cecea20) SHA1(78e3f066fbb32078a43478dfde53468b78cb487e))
    ROM_LOAD("pinnode-LPC1112_201-1_19_0.hex", 0x00675000, 0x00008784, CRC(779371e7) SHA1(f879628b8fe4f31c5095e3dadeeecc01887e850c))
    ROM_LOAD("pinnode-LPC1313-1_19_0.hex", 0x0067e000, 0x0001037d, CRC(ee4cfe70) SHA1(6dfb6ecbd9ab9009d9fac0e58883d70088e3e63c))
    ROM_LOAD("tmc2590node-LPC1313-1_19_0.hex", 0x0068f000, 0x00008784, CRC(c48a4469) SHA1(23b4b77deef4a75f493ede90b3297df5478a6a58))
    ROM_LOAD("tmc5041node-LPC1313-1_19_0.hex", 0x00698000, 0x00009e0c, CRC(8aba366c) SHA1(b1f7236d308d360fa764f0fb51e4f328677626e2))
    ROM_LOAD("ws2812node-LPC1313-1_19_0.hex", 0x006a2000, 0x00009e0c, CRC(60053846) SHA1(a3c5da5144f5f2adcf330b39f1ad5f4c9822f8d0))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x006ac000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x006cd000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x007f9000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00960000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00963000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00980000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x009eb000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00a01000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00a08000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00a25000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00a38000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00a3c000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00a4f000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00a9b000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00b14000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00b72000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00c65000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00c8d000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00cbe000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00cd6000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00cdb000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00d13000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00dd9000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00dda000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00dde000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(aero, 115h, "Aerosmith (Limited Edition 1.15.0)", 2017, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Aerosmith 1.16.0: 1.15's switches, coils and LEDs (the game's device tables, harness; the TICKET
/ DISPENSER is numbered 35, was 0, the solenoid order the same), boards (1, 8, 9, 10), root files and
/ kernel; its own program and conagent, and node firmware 1.33 (1.15: 1.19; two files more,
/ coil4_lednode and ws2812pinnode). The Pro of the same version is aero_116, below. 5.2 GB in 1358
/ files, 44 of them ROMs: aero_116h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
ROM_START(aero_116h)
  ROM_REGION(0x00e37000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(c644a4ad) SHA1(dd503ec057c3de3d8ea519de50e7550b22c32bfc))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(dd8b423b) SHA1(5b6ec673b102bdba543c20ecff37217be06fa10d))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(04417b21) SHA1(6bd80e1aec992168dd030e0fd0453ad89e582669))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(84212b5e) SHA1(0188aca42ee43d5ca5be92ead9c3fac8ec1c1b94))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(0c34491c) SHA1(fbdade898357b8788a556a769509914f28c76f4e))
    ROM_LOAD("game", 0x00071000, 0x00606268, CRC(7f3c87bd) SHA1(c0e9e3512f9e49aa3f0872a3b10b5e843b680b72))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00678000, 0x00009e0c, CRC(d6a982c5) SHA1(f3bfe5686ec045a70192bd4c1eab8162780ee57b))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00682000, 0x000092c8, CRC(7b53810e) SHA1(cf3353e3a4389e47cb0ed922cee59af797ac4c3d))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x0068c000, 0x0000bfe5, CRC(aa659964) SHA1(4a8e003eab27bb83a64abc4029101c585fecb0a2))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00698000, 0x00008784, CRC(a3cdebd0) SHA1(8d9256a7e627daa7f9d61337334244d91d23c4e4))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x006a1000, 0x00009e0c, CRC(1e9c3ae4) SHA1(6df01c438edca5e6ab96f5d8f888146682354f4e))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x006ab000, 0x00008784, CRC(d22fcf37) SHA1(083afd91c34a805e82ece90220703bc51f99c2e0))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x006b4000, 0x00008784, CRC(dd7479a0) SHA1(19ff5d60162ac97fda6298865eabb4ca078ca2eb))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x006bd000, 0x00008784, CRC(c15a4137) SHA1(eb49b37a4a11e3f49c95bb7c186c51f436025e87))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x006c6000, 0x00011a12, CRC(9b01bc54) SHA1(e9af193b81276b9ccf40b346bb1bf595677cb782))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x006d8000, 0x000092c8, CRC(e256e7ac) SHA1(469af495d42f76ac476b8c003ba37a705bd8d77a))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x006e2000, 0x0000a950, CRC(65929a1e) SHA1(e071fe1c0b8099d490fc7178b04045c851a31c0f))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x006ed000, 0x00009e0c, CRC(fc2f2399) SHA1(c68a3f6c05b95a5169b242d02cbd984ba576d022))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x006f7000, 0x0000cb29, CRC(ae34a111) SHA1(865f3449ef4035b7071b0db59cdcf1b78b89e967))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00704000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00725000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00851000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x009b8000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x009bb000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x009d8000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00a43000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00a59000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00a60000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00a7d000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00a90000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00a94000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00aa7000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00af3000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00b6c000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00bca000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00cbd000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00ce5000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00d16000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d2e000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d33000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00d6b000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e31000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e32000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e36000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(aero, 116h, 115h, "Aerosmith (Limited Edition 1.16.0)", 2017, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Aerosmith (Stern, 2017) - Pro
/ Its own program and conagent (folder aerosmith; it calls itself AEROSMITH PRO and has the alert
/ "PRE/LE CODE PRESENT ON PRO GAME"); the other 40 ROMs (node firmware 1.19), the root files and
/ the kernel are the LE 1.15.0's. The LE's cabinet numbers (coins 76-79, start 73, Lockdown Button
/ 70, tilt 81, slam 84; the CPU board's 101 on, interlock 123), without the mini playfield (node
/ 10: its control gate 23, centre drop target 24/25 and switch 55, orbits 43/44, exit 60, targets
/ 64-68; lamps 48-50, 114-128, 135, 156-160) or the upper left flipper (button 13, EOS 14; coil 8).
/ Switch 63 is the RIGHT RAMP EXIT (the LE's RIGHT RAMP ENTER, the same input), lamp 155 the UPPER
/ RAMP FLASH (the LE's 161, the same channel); its own TOP SCOOP FLASH (148). 19 coils, 93
/ switches, 161 LED channels, lamps to 155 and the topper's (12) 165-209, as the LE's; boards 1, 8,
/ 9. The set is named as upstream's are: a
/ Limited Edition with h (aero_115h), the Pro without. 5.2 GB in 1323 files, 42 of them ROMs:
/ aero_115/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(aero_115, "aerosmith", 209, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(12))
ROM_START(aero_115)
  ROM_REGION(0x00dd9000, REGION_USER1, 0)
    ROM_LOAD("coil4node-LPC1112_101-1_19_0.hex", 0x00000000, 0x00008784, CRC(39f0d8f2) SHA1(1bc100ffd72994c08553f0cc902b5e060f8415ff))
    ROM_LOAD("coil4node-LPC1112_201-1_19_0.hex", 0x00009000, 0x00008784, CRC(d29cfbef) SHA1(204163b4be9c05511cd0ad8172d645d5b50c5726))
    ROM_LOAD("coil4node-LPC1313-1_19_0.hex", 0x00012000, 0x0000f839, CRC(2ed6dade) SHA1(fb643126cca1193594027c04dc10f000a5bc8df4))
    ROM_LOAD("conagent", 0x00022000, 0x0003ccac, CRC(3c1ed9d6) SHA1(6dccfb659449cc9901f1bfb0acedb370ee13d3e9))
    ROM_LOAD("game", 0x0005f000, 0x005c890c, CRC(4d5a634e) SHA1(3007b4642201cc724d52e356cd37a995327d6887))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_19_0.hex", 0x00628000, 0x00009e0c, CRC(22e7fad7) SHA1(b384f8d7f11cd053b8e5362cc7a7a012cdbc2d80))
    ROM_LOAD("hdminode-LPC1313-1_19_0.hex", 0x00632000, 0x0000b494, CRC(1bcf282e) SHA1(626afd979339e58a87cac372f12962af24057fa4))
    ROM_LOAD("lcdnode-LPC1113_302-1_19_0.hex", 0x0063e000, 0x0000bfe5, CRC(f040bb5a) SHA1(4b37f4b013858e20a761f241395c5eadac977cf6))
    ROM_LOAD("magsensornode-LPC812-1_19_0.hex", 0x0064a000, 0x00008784, CRC(24ef1be4) SHA1(b955df2618897e067bf8ef0588f4071efdc6bfb6))
    ROM_LOAD("node4-LPC1124_303-1_19_0.hex", 0x00653000, 0x00009e0c, CRC(6629fcb8) SHA1(107e22cd606c87d7f1b58abd7669ab6aec40e25e))
    ROM_LOAD("node4-LPC812-1_19_0.hex", 0x0065d000, 0x00008784, CRC(c7c43677) SHA1(89f1e6c5c35bf67a58d6e200212c978a5fa3aaf9))
    ROM_LOAD("pinnode-LPC1112_101-1_19_0.hex", 0x00666000, 0x00008784, CRC(2cecea20) SHA1(78e3f066fbb32078a43478dfde53468b78cb487e))
    ROM_LOAD("pinnode-LPC1112_201-1_19_0.hex", 0x0066f000, 0x00008784, CRC(779371e7) SHA1(f879628b8fe4f31c5095e3dadeeecc01887e850c))
    ROM_LOAD("pinnode-LPC1313-1_19_0.hex", 0x00678000, 0x0001037d, CRC(ee4cfe70) SHA1(6dfb6ecbd9ab9009d9fac0e58883d70088e3e63c))
    ROM_LOAD("tmc2590node-LPC1313-1_19_0.hex", 0x00689000, 0x00008784, CRC(c48a4469) SHA1(23b4b77deef4a75f493ede90b3297df5478a6a58))
    ROM_LOAD("tmc5041node-LPC1313-1_19_0.hex", 0x00692000, 0x00009e0c, CRC(8aba366c) SHA1(b1f7236d308d360fa764f0fb51e4f328677626e2))
    ROM_LOAD("ws2812node-LPC1313-1_19_0.hex", 0x0069c000, 0x00009e0c, CRC(60053846) SHA1(a3c5da5144f5f2adcf330b39f1ad5f4c9822f8d0))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x006a6000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x006c7000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x007f3000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x0095a000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x0095d000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x0097a000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x009e5000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x009fb000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00a02000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00a1f000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00a32000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00a36000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00a49000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00a95000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00b0e000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00b6c000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00c5f000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00c87000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00cb8000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00cd0000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00cd5000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00d0d000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00dd3000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00dd4000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00dd8000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(aero_115, "Aerosmith (Pro 1.15.0)", 2017, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Aerosmith 1.16.0 - Pro: the Pro 1.15's switches, coils and LEDs (the TICKET DISPENSER numbered 35,
/ was 0) and boards (1, 8, 9); its own program and conagent; the other 42 ROMs, the root files and
/ the kernel are the LE 1.16.0's (node firmware 1.33). 5.2 GB in 1358 files, 44 of them ROMs:
/ aero_116/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(aero_116, "aerosmith", 209, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(12))
ROM_START(aero_116)
  ROM_REGION(0x00e2e000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(c644a4ad) SHA1(dd503ec057c3de3d8ea519de50e7550b22c32bfc))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(dd8b423b) SHA1(5b6ec673b102bdba543c20ecff37217be06fa10d))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(04417b21) SHA1(6bd80e1aec992168dd030e0fd0453ad89e582669))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(84212b5e) SHA1(0188aca42ee43d5ca5be92ead9c3fac8ec1c1b94))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(e41da088) SHA1(b7eb9338c2d7441279625b29794ef2fdaca1bb3b))
    ROM_LOAD("game", 0x00071000, 0x005fdaa8, CRC(d871e467) SHA1(bdd78022ad6f4231dd43ec0b9643a2eb2403f9a4))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x0066f000, 0x00009e0c, CRC(d6a982c5) SHA1(f3bfe5686ec045a70192bd4c1eab8162780ee57b))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00679000, 0x000092c8, CRC(7b53810e) SHA1(cf3353e3a4389e47cb0ed922cee59af797ac4c3d))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00683000, 0x0000bfe5, CRC(aa659964) SHA1(4a8e003eab27bb83a64abc4029101c585fecb0a2))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x0068f000, 0x00008784, CRC(a3cdebd0) SHA1(8d9256a7e627daa7f9d61337334244d91d23c4e4))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x00698000, 0x00009e0c, CRC(1e9c3ae4) SHA1(6df01c438edca5e6ab96f5d8f888146682354f4e))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x006a2000, 0x00008784, CRC(d22fcf37) SHA1(083afd91c34a805e82ece90220703bc51f99c2e0))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x006ab000, 0x00008784, CRC(dd7479a0) SHA1(19ff5d60162ac97fda6298865eabb4ca078ca2eb))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x006b4000, 0x00008784, CRC(c15a4137) SHA1(eb49b37a4a11e3f49c95bb7c186c51f436025e87))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x006bd000, 0x00011a12, CRC(9b01bc54) SHA1(e9af193b81276b9ccf40b346bb1bf595677cb782))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x006cf000, 0x000092c8, CRC(e256e7ac) SHA1(469af495d42f76ac476b8c003ba37a705bd8d77a))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x006d9000, 0x0000a950, CRC(65929a1e) SHA1(e071fe1c0b8099d490fc7178b04045c851a31c0f))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x006e4000, 0x00009e0c, CRC(fc2f2399) SHA1(c68a3f6c05b95a5169b242d02cbd984ba576d022))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x006ee000, 0x0000cb29, CRC(ae34a111) SHA1(865f3449ef4035b7071b0db59cdcf1b78b89e967))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x006fb000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0071c000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00848000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x009af000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x009b2000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x009cf000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00a3a000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00a50000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00a57000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00a74000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00a87000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00a8b000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00a9e000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00aea000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00b63000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00bc1000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00cb4000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00cdc000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00d0d000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d25000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d2a000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00d62000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e28000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e29000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e2d000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEFNV(aero_116, aero_115, "Aerosmith (Pro 1.16.0)", 2017, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Deadpool (Stern, 2018) - Limited Edition
/ A newer SDK than Aerosmith's: 48-byte device entries with the types numbered its own way, coil
/ numbers packed with their device index, the CPU board's switches numbered from 1001 (so the coin
/ door interlock is 124), its art in S3TC. No upper flipper; six coin switches (86-90, 92); the
/ Action Button (80) on the lockdown bar. The topper (node 12, optional) is fitted: lamps 180-194 and a
/ motor the library turns (mech 0), its places Motor Up, Mid and Down (220-222). The optional ETopper's
/ LEDs (Light References 2000 on) are not lamps. The set is the game folder and the root
/ partition's files the game needs, 2.7 GB in
/ 445 files (dpool_116h.zip or the folder dpool_116h/), 44 of them ROMs
/-------------------------------------------------------------------*/
SPIKE2_INIT(dpool, "deadpool_le", 289, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 86, 87, 88, 89, 91, 94), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(dpool_116h)
  ROM_REGION(0x00ec1000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(e81ad7f9) SHA1(5298d0c2007c56cfee8dc5a10e9b54ad9dc777ff))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(e2d08d8a) SHA1(523c85635b5e6273fc5733281271c37224e73aa8))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(f5346e19) SHA1(467bd2f15015c3820dcf4b2d1b7018d96f97666b))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(b3a28662) SHA1(e05c0ff44c1e6271ab12c1dfaecb51bde02c1604))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(8857634f) SHA1(ef2f4cd590dffe4d62fc42212ae96c4c29fdbe32))
    ROM_LOAD("game", 0x00071000, 0x00690894, CRC(86650aad) SHA1(f2eeca5e3c84b697ae485e76253ae3f5a847697f))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00702000, 0x00009e0c, CRC(82557634) SHA1(ff21a3180bc21b8b8a27d955c6b314556f49fb81))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x0070c000, 0x000092c8, CRC(73a5bec5) SHA1(7f9edc5621d9e8b8dc062eeaadee887e8322ac1e))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00716000, 0x0000bfe5, CRC(8a9c8d19) SHA1(e416f8acb1a5c1254340918bd5c378264a572df3))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00722000, 0x00008784, CRC(64760daa) SHA1(90eff495deb23fdfd7ba419150fbe98ea9da02e4))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x0072b000, 0x00009e0c, CRC(0abac934) SHA1(179b23250d23e98f156bd854209f2caa53f1d899))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00735000, 0x00008784, CRC(8802bfba) SHA1(79a2d4eed6733a937d3d32f529b82fdcf1679f46))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0073e000, 0x00008784, CRC(e419c037) SHA1(d3a830e34810fc332eb02a02e44e14c937289a19))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00747000, 0x00008784, CRC(cc4a68a5) SHA1(946f1c7aa118afc098e09f8d0527edf743a91f5f))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x00750000, 0x00011a12, CRC(7d5c132b) SHA1(6ea90545b72a1fd44184fa15164496bf41e4bce6))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x00762000, 0x000092c8, CRC(b1dd14e8) SHA1(eba4d3ab1fa2f724762ac35890539d650c6971a3))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0076c000, 0x0000a950, CRC(3c41e84c) SHA1(d706116434ce8e264aee20808228631124ad43c4))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00777000, 0x00009e0c, CRC(136d9ac9) SHA1(b84cd9862ec5bbc731e8ee23e2d4e16344b11e01))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x00781000, 0x0000cb29, CRC(33755760) SHA1(061b237e3b254adeceec0b7bb00e93d90fd0df74))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0078e000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x007af000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x008db000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00a42000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00a45000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00a62000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00acd000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00ae3000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00aea000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00b07000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00b1a000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00b1e000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00b31000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00b7d000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00bf6000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00c54000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00d47000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00d6f000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00da0000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00db8000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00dbd000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00df5000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00ebb000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00ebc000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00ec0000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(dpool, 116h, "Deadpool (Limited Edition 1.16.0)", 2018, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Deadpool (Stern, 2018) - Pro
/ Its own program and conagent; the other 42 ROMs are the LE's. The LE's cabinet numbers (coins
/ 86-89, 90, 92; start 83; the Action Button 80 on the lockdown bar; tilt 91, slam 94; the coin door
/ interlock 124) and Lil' Deadpool 3-bank (48-50, trip 15, reset 16), without the drop banks behind
/ DEAD and POOL (standup targets 30-37 here), the up/down ramp (Shooter Lane 2 is 28) and the disco
/ ball's motor; one control gate (24, the left). Six balls. 18 coils, 103 switches, 475 LED channels,
/ lamps to 289 and the topper as the LE's (the optional ETopper's from 2000 on are not lamps). The
/ set is named as
/ upstream's are: a Limited Edition with h (dpool_116h), the Pro without. 2.8 GB in 446 files, 44 of
/ them ROMs: dpool_116/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(dpool_116, "deadpool_pro", 289, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 86, 87, 88, 89, 91, 94), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(dpool_116)
  ROM_REGION(0x00ebf000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(e81ad7f9) SHA1(5298d0c2007c56cfee8dc5a10e9b54ad9dc777ff))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(e2d08d8a) SHA1(523c85635b5e6273fc5733281271c37224e73aa8))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(f5346e19) SHA1(467bd2f15015c3820dcf4b2d1b7018d96f97666b))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(b3a28662) SHA1(e05c0ff44c1e6271ab12c1dfaecb51bde02c1604))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(71f40fa7) SHA1(1aba4d2e3d47dd93bbeca4eeecfc364d8c6ad246))
    ROM_LOAD("game", 0x00071000, 0x0068e34c, CRC(91b0c713) SHA1(dd7876d6a16361522f4e75b858b6dc2db06a13b4))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00700000, 0x00009e0c, CRC(82557634) SHA1(ff21a3180bc21b8b8a27d955c6b314556f49fb81))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x0070a000, 0x000092c8, CRC(73a5bec5) SHA1(7f9edc5621d9e8b8dc062eeaadee887e8322ac1e))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00714000, 0x0000bfe5, CRC(8a9c8d19) SHA1(e416f8acb1a5c1254340918bd5c378264a572df3))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00720000, 0x00008784, CRC(64760daa) SHA1(90eff495deb23fdfd7ba419150fbe98ea9da02e4))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x00729000, 0x00009e0c, CRC(0abac934) SHA1(179b23250d23e98f156bd854209f2caa53f1d899))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00733000, 0x00008784, CRC(8802bfba) SHA1(79a2d4eed6733a937d3d32f529b82fdcf1679f46))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0073c000, 0x00008784, CRC(e419c037) SHA1(d3a830e34810fc332eb02a02e44e14c937289a19))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00745000, 0x00008784, CRC(cc4a68a5) SHA1(946f1c7aa118afc098e09f8d0527edf743a91f5f))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0074e000, 0x00011a12, CRC(7d5c132b) SHA1(6ea90545b72a1fd44184fa15164496bf41e4bce6))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x00760000, 0x000092c8, CRC(b1dd14e8) SHA1(eba4d3ab1fa2f724762ac35890539d650c6971a3))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0076a000, 0x0000a950, CRC(3c41e84c) SHA1(d706116434ce8e264aee20808228631124ad43c4))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00775000, 0x00009e0c, CRC(136d9ac9) SHA1(b84cd9862ec5bbc731e8ee23e2d4e16344b11e01))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x0077f000, 0x0000cb29, CRC(33755760) SHA1(061b237e3b254adeceec0b7bb00e93d90fd0df74))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0078c000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x007ad000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x008d9000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00a40000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00a43000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00a60000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00acb000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00ae1000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00ae8000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00b05000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00b18000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00b1c000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00b2f000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00b7b000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00bf4000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00c52000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00d45000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00d6d000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00d9e000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00db6000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00dbb000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00df3000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00eb9000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00eba000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00ebe000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END

CORE_GAMEDEFNV(dpool_116, "Deadpool (Pro 1.16.0)", 2018, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Dungeons & Dragons (Stern, 2025) - Limited Edition
/ Deadpool's SDK, system 2.7.0. An upper right flipper (button 14, EOS 24; coil 9); six coin
/ switches (96-100, 102); the Action Button (90) on the lockdown bar; the coin door interlock is
/ 1024. A QR scanner board (node 4). The LE's dragon turns and nods on
/ two steppers (node 10, which the program marks optional: mech 0 left/right, 1 up/down, in steps
/ from home). The topper, a treasure chest, is fitted too (node 12, coil4node, also optional): its
/ lights are lamps 300-343 (TREASURE CHEST 300-312, gold, warrior, eyes and torches 314-326, Chest
/ Left/Right RGB 328-333, Lid Left/Center/Right RGB 335-343); its lid is the board's motor channel 2
/ (Motor A, driven on the board's own LED lines 346-348), mech 2: -1 toward Topper Mouth (232, the
/ lid open on the teeth), +1 toward Topper Gold (231, open on the gold), 0 stopped; closed between.
/ The game ends each run itself when it sees the switch, so the table moves the lid and sets them.
/ The shooter knob's LEDs (all three Light Reference 1400) are not lamps. 7.3 GB in
/ 1160 files, 44 of them ROMs: as a folder, dnd_101h/, or a zip
/-------------------------------------------------------------------*/
SPIKE2_INIT(dnd, "dungeons_and_dragons_le", 343, FLIP_L | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 14, 0, 24, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(7) | SPIKE2_BOARD(10) | SPIKE2_BOARD(12))
ROM_START(dnd_101h)
  ROM_REGION(0x00f9f000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(426869b2) SHA1(36687b5e1747dd5c958acafe182cf760a922ec51))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(21bf91b8) SHA1(a2bb86d8be25770ff39c35d3841b00bcf38dd89e))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(22bb1700) SHA1(9c4ea7b44ce4079c0b338bee2c4c98748efd562b))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(7179ac76) SHA1(594518be509ccd3834fee88db79be381594cd22b))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(500b2d13) SHA1(e490d647f8e82fdb57c8fd642ce883544da2b60d))
    ROM_LOAD("game", 0x00071000, 0x0076eb98, CRC(dbeeaac1) SHA1(3a08a794e85b6d872d18cc52d99b4249fadc0f65))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x007e0000, 0x00009e0c, CRC(25332b93) SHA1(8a452ad0d5cfc2a093836c8bc7a635cdc3290b58))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x007ea000, 0x000092c8, CRC(f44ab65e) SHA1(7825aed2d023491fff5df68c763dd010d3d2995f))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x007f4000, 0x0000bfe5, CRC(17c87a7b) SHA1(efc92d928060689a06d1d0652648da8a1ed591fd))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00800000, 0x00008784, CRC(24a043c0) SHA1(7eea981875ab7805d4d6657c34858d67f6e68695))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x00809000, 0x00009e0c, CRC(974fc2c2) SHA1(91c6f154db1b41bddd8c06a49ecb707662e4e747))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00813000, 0x00008784, CRC(127709ca) SHA1(c26c1c173b6a5bcdcc9301337156f527ad6e5edf))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0081c000, 0x00008784, CRC(cf3b50f4) SHA1(2682183862970a85aeaaf76995d63ef377386314))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00825000, 0x00008784, CRC(d55272ff) SHA1(bb2909f0e99c65d9e96be84ce4ab4476d98a6706))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0082e000, 0x00011a12, CRC(a09c70a9) SHA1(70922dcf0c5998eddd8c009f8ae2f471003506fe))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x00840000, 0x000092c8, CRC(f033d706) SHA1(ed53238bfe972649540cda7778a9ca36b18d323e))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0084a000, 0x0000a950, CRC(82e1d213) SHA1(277aefaed0d65b30779302a7d23a911245ce6a8a))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00855000, 0x00009e0c, CRC(9eab922f) SHA1(66e9d57cdf3fe72d86f04bb6cd3408a40d4edfc2))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x0085f000, 0x0000cb29, CRC(81d5dd7d) SHA1(0fb38b99ff048238f2e4bee3f2cc921d985cd4eb))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0086c000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0088d000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x009b9000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00b20000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00b23000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00b40000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00bab000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00bc1000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00bc8000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00be5000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00bf8000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00bfc000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00c0f000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00c5b000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00cd4000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00d32000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00e25000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00e4d000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00e7e000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00e96000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00e9b000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00ed3000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00f99000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00f9a000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00f9e000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(dnd, 101h, "Dungeons & Dragons (Limited Edition 1.01.0)", 2025, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Dungeons & Dragons 1.10.0: the same flippers and boards; the chest's switches change: Topper
/ Mouth (232) is Topper Teeth, Topper Closed (233) is new (closed with the lid shut), and none of
/ the three is active high (1.01's Gold and Mouth are). Node firmware 1.37. 7.3 GB in
/ 1161 files, 44 of them ROMs: dnd_110h/ or a zip
/-------------------------------------------------------------------*/
ROM_START(dnd_110h)
  ROM_REGION(0x00fa2000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_37_0.hex", 0x00000000, 0x00010ec1, CRC(1a524d7d) SHA1(3d8824cb30397f2303baff179331db46efcb4148))
    ROM_LOAD("coil4node-LPC1112_101-1_37_0.hex", 0x00011000, 0x00008784, CRC(aa33280d) SHA1(af757b223894332e855d3cf5897dc3aafbe4ea92))
    ROM_LOAD("coil4node-LPC1112_201-1_37_0.hex", 0x0001a000, 0x00008784, CRC(6a559a15) SHA1(badeca962c72c631e8ec7fba1682ced5d764e539))
    ROM_LOAD("coil4node-LPC1313-1_37_0.hex", 0x00023000, 0x00010ec1, CRC(136892a2) SHA1(c3047f0cd41af8bd587496e1222ad48bd6de570a))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(5afd4e60) SHA1(3e6877c2dd038bce66e973f9be9e4e0d577d1db8))
    ROM_LOAD("game", 0x00071000, 0x00771f90, CRC(8b88ff14) SHA1(881f7b15a7c2653e6117f5b618c400ea339d15e2))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_37_0.hex", 0x007e3000, 0x00009e0c, CRC(c0b0f15e) SHA1(0e92f3388aed76e8255ab92e1164005c6ac3cacb))
    ROM_LOAD("hdminode-LPC1313-1_37_0.hex", 0x007ed000, 0x000092c8, CRC(bef4fbdc) SHA1(11228dfcc7e5771279ee76a11b85439763ef1eb8))
    ROM_LOAD("lcdnode-LPC1113_302-1_37_0.hex", 0x007f7000, 0x0000bfe5, CRC(c25acbec) SHA1(4469fcd5b8692622787a6318b1eceae17167a370))
    ROM_LOAD("magsensornode-LPC812-1_37_0.hex", 0x00803000, 0x00008784, CRC(28d33ed7) SHA1(1b5096765d1903fe8b7dcdbaabcadbb5953c3b59))
    ROM_LOAD("node4-LPC1124_303-1_37_0.hex", 0x0080c000, 0x00009e0c, CRC(6e33cd8c) SHA1(aa6a7a2015304adce6203a9b2387a6f677c69079))
    ROM_LOAD("node4-LPC812-1_37_0.hex", 0x00816000, 0x00008784, CRC(f6fc4fc8) SHA1(3880b27b3a6360b10237bfc78015f78c4ab0f582))
    ROM_LOAD("pinnode-LPC1112_101-1_37_0.hex", 0x0081f000, 0x00008784, CRC(0aa57f0c) SHA1(ac79984865b7cab9fc2d76576a2de1add8e44478))
    ROM_LOAD("pinnode-LPC1112_201-1_37_0.hex", 0x00828000, 0x00008784, CRC(2717498a) SHA1(86238f05437c0f9d96df158fa6496a1628670402))
    ROM_LOAD("pinnode-LPC1313-1_37_0.hex", 0x00831000, 0x00012556, CRC(1097862e) SHA1(c8c7c192162c0d72ca9d0ddbfe07678e28591985))
    ROM_LOAD("tmc2590node-LPC1313-1_37_0.hex", 0x00844000, 0x000092c8, CRC(ac640d60) SHA1(1459a4f94afdcb1d196732174e4c52b3d5bbe430))
    ROM_LOAD("tmc5041node-LPC1313-1_37_0.hex", 0x0084e000, 0x0000a950, CRC(72a586a5) SHA1(727a0739fce97166e3cec2372b94d6bae6f04def))
    ROM_LOAD("ws2812node-LPC1313-1_37_0.hex", 0x00859000, 0x00009e0c, CRC(9a77eba1) SHA1(b792dcde51f9deb18940a9f81b41c230ef873fb7))
    ROM_LOAD("ws2812pinnode-LPC1313-1_37_0.hex", 0x00863000, 0x0000bfe5, CRC(f1b909a8) SHA1(d40b66b3c3d9edaf842a3ca47ceeaf85a0cd0b2d))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0086f000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00890000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x009bc000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00b23000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00b26000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00b43000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00bae000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00bc4000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00bcb000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00be8000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00bfb000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00bff000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00c12000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00c5e000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00cd7000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00d35000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00e28000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00e50000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00e81000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00e99000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00e9e000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00ed6000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00f9c000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00f9d000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00fa1000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(dnd, 110h, 101h, "Dungeons & Dragons (Limited Edition 1.10.0)", 2025, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Dungeons & Dragons 1.11.0: 1.10's switches, flippers and boards (the chest's three switches);
/ a new adjustment, Allow Topper Attract Sounds. Node firmware 1.41. 7.3 GB in 1161 files, 44 of
/ them ROMs: dnd_111h/ or a zip
/-------------------------------------------------------------------*/
ROM_START(dnd_111h)
  ROM_REGION(0x00fa7000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_41_0.hex", 0x00000000, 0x00011a12, CRC(1b67a120) SHA1(6f0dce862c47ac863d891589153e946293cee30e))
    ROM_LOAD("coil4node-LPC1112_101-1_41_0.hex", 0x00012000, 0x00008784, CRC(205290a4) SHA1(0d8616c15a3b023526d2bb31a9b38bca2fec2845))
    ROM_LOAD("coil4node-LPC1112_201-1_41_0.hex", 0x0001b000, 0x00008784, CRC(a5d2d4f2) SHA1(9856b8e9274605818d30fe1346ee110ccc7e260d))
    ROM_LOAD("coil4node-LPC1313-1_41_0.hex", 0x00024000, 0x00011a12, CRC(cf596974) SHA1(9b71c4eb3d4fca094d11a2649fa11e755388c6b0))
    ROM_LOAD("conagent", 0x00036000, 0x0003cd88, CRC(c651691b) SHA1(5ed14ef47aeefbcc80a7d0d271ff39d028bb16a8))
    ROM_LOAD("game", 0x00073000, 0x007739d0, CRC(31d3d50d) SHA1(f84d2a972cab147c033e5c7767617ccebb913f2f))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_41_0.hex", 0x007e7000, 0x00009e0c, CRC(d69281ff) SHA1(8c6875c952d53c5fcc6d1d247b7cd2975d92dd49))
    ROM_LOAD("hdminode-LPC1313-1_41_0.hex", 0x007f1000, 0x000092c8, CRC(24b64e6f) SHA1(8caaceda4ad675f1a10d9f0d6302b7ad415acbe9))
    ROM_LOAD("lcdnode-LPC1113_302-1_41_0.hex", 0x007fb000, 0x0000bfe5, CRC(a50e082a) SHA1(2abf70166ff0be245191ad815b55c75e326c01c7))
    ROM_LOAD("magsensornode-LPC812-1_41_0.hex", 0x00807000, 0x00008784, CRC(e6dfdb32) SHA1(4feb62a300102af94fcb12f8715e18b674c37bc8))
    ROM_LOAD("node4-LPC1124_303-1_41_0.hex", 0x00810000, 0x00009e0c, CRC(6940abe1) SHA1(6a453a94f1ede6a5e7e48d2ec60d7465009352bf))
    ROM_LOAD("node4-LPC812-1_41_0.hex", 0x0081a000, 0x00008784, CRC(85936c7b) SHA1(eb0c2158aed36c09f845933b22b3efacde43f16b))
    ROM_LOAD("pinnode-LPC1112_101-1_41_0.hex", 0x00823000, 0x00008784, CRC(ab688c41) SHA1(ebbb3ffc2f021797a5798110e82f0bf86b66a3b7))
    ROM_LOAD("pinnode-LPC1112_201-1_41_0.hex", 0x0082c000, 0x00008784, CRC(baefc77f) SHA1(18e75bd8210fff85ae0ec88c6387213dcddcf1c6))
    ROM_LOAD("pinnode-LPC1313-1_41_0.hex", 0x00835000, 0x00012556, CRC(50467581) SHA1(5a6c7ec823d55196dd8b6865477f2949369f24e1))
    ROM_LOAD("tmc2590node-LPC1313-1_41_0.hex", 0x00848000, 0x000092c8, CRC(689fc1f2) SHA1(e48a11dd257c652a3f337c4c9ee05367c629f336))
    ROM_LOAD("tmc5041node-LPC1313-1_41_0.hex", 0x00852000, 0x0000a950, CRC(d9ba06e4) SHA1(0fb83aac88f4d5781bcc8333297b541601170d83))
    ROM_LOAD("ws2812node-LPC1313-1_41_0.hex", 0x0085d000, 0x00009e0c, CRC(c8b8c237) SHA1(33309bc3c90422e619ed23d8fa89a69ce7fd8048))
    ROM_LOAD("ws2812pinnode-LPC1313-1_41_0.hex", 0x00867000, 0x0000cb29, CRC(fafb68b5) SHA1(a563e7eee21c7fc638362ab1cefa49a6aeed33b6))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00874000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00895000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x009c1000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00b28000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00b2b000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00b48000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00bb3000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00bc9000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00bd0000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00bed000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00c00000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00c04000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00c17000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00c63000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00cdc000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00d3a000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00e2d000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00e55000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00e86000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00e9e000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00ea3000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00edb000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00fa1000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00fa2000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00fa6000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(dnd, 111h, 101h, "Dungeons & Dragons (Limited Edition 1.11.0)", 2025, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Dungeons & Dragons (Stern, 2025) - Pro
/ Its own program and conagent (folder dungeons_and_dragons_pro); the other 42 ROMs (node firmware
/ 1.41), the root files and the kernel are the LE 1.11.0's. The LE's cabinet numbers (coins 96-99,
/ START 93, the Action Button 90, tilt 101, slam 104, interlock 1024), the upper right flipper (14,
/ EOS 24; coil 9) and the QR scanner board (node 4), without the dragon's lock (Dragon Hold 1-4,
/ 44-47, and Stack, 48; the Diverter, 13, that feeds it), the Dragon VUK (12), the Dungeon (coil 16,
/ optos 56, 57) and the dragon's steppers (node 10: no devices; switches 50-52); the dragon has a
/ Dragon Up Down coil (19) on the Diverter's output. 51 is the Magnet Virtual CB (a virtual switch).
/ Its program has the LE's treasure chest topper (node 12: lamps 300-343, Topper Gold, Teeth, Closed
/ 231-233, the lid's Motor A), fitted as there; the lid is mech 0 here, as the dragon has no motors.
/ Lamps to 343. 92 switches, 18 coils, 291 LED channels, boards 1, 4, 8, 9, 12. The set is named as upstream's are: a Limited Edition
/ with h (dnd_111h), the Pro without. 7.3 GB in 1161 files, 44 of them ROMs: dnd_111/ or a zip
/-------------------------------------------------------------------*/
SPIKE2_INIT(dnd_111, "dungeons_and_dragons_pro", 343, FLIP_L | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 14, 0, 24, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(dnd_111)
  ROM_REGION(0x00f97000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_41_0.hex", 0x00000000, 0x00011a12, CRC(1b67a120) SHA1(6f0dce862c47ac863d891589153e946293cee30e))
    ROM_LOAD("coil4node-LPC1112_101-1_41_0.hex", 0x00012000, 0x00008784, CRC(205290a4) SHA1(0d8616c15a3b023526d2bb31a9b38bca2fec2845))
    ROM_LOAD("coil4node-LPC1112_201-1_41_0.hex", 0x0001b000, 0x00008784, CRC(a5d2d4f2) SHA1(9856b8e9274605818d30fe1346ee110ccc7e260d))
    ROM_LOAD("coil4node-LPC1313-1_41_0.hex", 0x00024000, 0x00011a12, CRC(cf596974) SHA1(9b71c4eb3d4fca094d11a2649fa11e755388c6b0))
    ROM_LOAD("conagent", 0x00036000, 0x0003cd88, CRC(05d07d0b) SHA1(e1a456f0c43cf548b9821ddb11db36f2e05db887))
    ROM_LOAD("game", 0x00073000, 0x00763ba0, CRC(f8dae0f7) SHA1(13c6ce01e187d11aa4e0358ffdc8f803c934f2ed))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_41_0.hex", 0x007d7000, 0x00009e0c, CRC(d69281ff) SHA1(8c6875c952d53c5fcc6d1d247b7cd2975d92dd49))
    ROM_LOAD("hdminode-LPC1313-1_41_0.hex", 0x007e1000, 0x000092c8, CRC(24b64e6f) SHA1(8caaceda4ad675f1a10d9f0d6302b7ad415acbe9))
    ROM_LOAD("lcdnode-LPC1113_302-1_41_0.hex", 0x007eb000, 0x0000bfe5, CRC(a50e082a) SHA1(2abf70166ff0be245191ad815b55c75e326c01c7))
    ROM_LOAD("magsensornode-LPC812-1_41_0.hex", 0x007f7000, 0x00008784, CRC(e6dfdb32) SHA1(4feb62a300102af94fcb12f8715e18b674c37bc8))
    ROM_LOAD("node4-LPC1124_303-1_41_0.hex", 0x00800000, 0x00009e0c, CRC(6940abe1) SHA1(6a453a94f1ede6a5e7e48d2ec60d7465009352bf))
    ROM_LOAD("node4-LPC812-1_41_0.hex", 0x0080a000, 0x00008784, CRC(85936c7b) SHA1(eb0c2158aed36c09f845933b22b3efacde43f16b))
    ROM_LOAD("pinnode-LPC1112_101-1_41_0.hex", 0x00813000, 0x00008784, CRC(ab688c41) SHA1(ebbb3ffc2f021797a5798110e82f0bf86b66a3b7))
    ROM_LOAD("pinnode-LPC1112_201-1_41_0.hex", 0x0081c000, 0x00008784, CRC(baefc77f) SHA1(18e75bd8210fff85ae0ec88c6387213dcddcf1c6))
    ROM_LOAD("pinnode-LPC1313-1_41_0.hex", 0x00825000, 0x00012556, CRC(50467581) SHA1(5a6c7ec823d55196dd8b6865477f2949369f24e1))
    ROM_LOAD("tmc2590node-LPC1313-1_41_0.hex", 0x00838000, 0x000092c8, CRC(689fc1f2) SHA1(e48a11dd257c652a3f337c4c9ee05367c629f336))
    ROM_LOAD("tmc5041node-LPC1313-1_41_0.hex", 0x00842000, 0x0000a950, CRC(d9ba06e4) SHA1(0fb83aac88f4d5781bcc8333297b541601170d83))
    ROM_LOAD("ws2812node-LPC1313-1_41_0.hex", 0x0084d000, 0x00009e0c, CRC(c8b8c237) SHA1(33309bc3c90422e619ed23d8fa89a69ce7fd8048))
    ROM_LOAD("ws2812pinnode-LPC1313-1_41_0.hex", 0x00857000, 0x0000cb29, CRC(fafb68b5) SHA1(a563e7eee21c7fc638362ab1cefa49a6aeed33b6))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00864000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00885000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x009b1000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00b18000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00b1b000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00b38000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00ba3000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00bb9000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00bc0000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00bdd000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00bf0000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00bf4000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00c07000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00c53000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00ccc000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00d2a000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00e1d000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00e45000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00e76000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00e8e000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00e93000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00ecb000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00f91000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00f92000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00f96000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(dnd_111, "Dungeons & Dragons (Pro 1.11.0)", 2025, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ James Bond 007 60th Anniversary (Stern, 2022) - Limited Edition
/ Deadpool's SDK, system 2.7.0. Its one screen is an 800x480 LCD in the playfield (machine driver
/ spike2_800). Its cabinet switches go past 100 (coins 101-105, 107; tilt 106, slam 109, start 98,
/ Action Button 95), so the CPU board's are 1001 on (interlock 1024); its score reels' board
/ (node 6) has virtual switches with the same numbers, which get none. The reels are four steppers
/ there (mechs 0-3: the 1s, 10s, 100s, 1000s; 200 steps a turn), calibrated once (README "Spike
/ 2's stepper board"). A free-turning wheel is read by a magnetic angle sensor: a table sets its
/ angle's bits on switches 71-80 (a closed switch a 1) and the board raises 82 itself (README
/ "Bond's wheel angle sensor"). The topper (node 12, optional) is fitted: lamps 180-494, 105 RGB
/ lights. 0.97 GB in
/ 249 files, 44 of them ROMs: jb60_111h/ or a zip
/-------------------------------------------------------------------*/
SPIKE2_INIT_LCD(jb60, "james_bond_60th_le", 494, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 101, 102, 103, 104, 106, 109), SPIKE2_BOARD(12), spike2_lcd800, 800, 480)
ROM_START(jb60_111h)
  ROM_REGION(0x00e14000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(b884978e) SHA1(c64ded69eee24fe5145db8058ba137953ae81c2c))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(01bdca81) SHA1(a96f3cdb77994ae1a3212712a0729af8a90c3e6c))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(4cf6fda8) SHA1(95c7fe0472b9620632b52bf4b4136a2059b1d79d))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(6133f5ce) SHA1(ed43f5fa948cab51457c1b63909f22fe51620aa7))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(0b352f64) SHA1(72354d8a9010db6f88fe979df0bad122daa5206a))
    ROM_LOAD("game", 0x00071000, 0x005e3938, CRC(b6b8eaea) SHA1(c870f3bc6c56333dae1b27766c6dcdce5a9e8ba2))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00655000, 0x00009e0c, CRC(2a738477) SHA1(b315b04c360ea7a6e0fbb25153899d2e28d5e792))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x0065f000, 0x000092c8, CRC(10a4bca5) SHA1(b3d9410e239053a9894643cfe9647a9e67604636))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00669000, 0x0000bfe5, CRC(f49c3f29) SHA1(b8a70fc93a66154ec209ab80e67d195cd04aac28))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00675000, 0x00008784, CRC(70c81c0c) SHA1(7c0d26cf511a322c0c2df172c588914f2da6f068))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x0067e000, 0x00009e0c, CRC(70a15131) SHA1(177f443d302607586237df4769158bbf9999b54f))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00688000, 0x00008784, CRC(f639be6d) SHA1(c8d0bb77755b23e40e620bc454ec58f8741807c5))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x00691000, 0x00008784, CRC(24259469) SHA1(95cffe46d498c048b1167efcae352b4786ac8cbf))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x0069a000, 0x00008784, CRC(afb87ee9) SHA1(5c14b1ddbcc534d9c83629836d315e949ce6b7cb))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x006a3000, 0x00011a12, CRC(e578f36f) SHA1(4cd0aac748a30b770317ab61764565752a8f32da))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x006b5000, 0x000092c8, CRC(7af4a6f7) SHA1(19cb4404b1146ecd41d197e26b69a81db9776fcb))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x006bf000, 0x0000a950, CRC(b4f0a0b6) SHA1(b1b4375eec1a156cf765eeec715650115e2980ac))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x006ca000, 0x00009e0c, CRC(500495c4) SHA1(027809a78d2b4fcde1cdda73f9a5522502c535b3))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x006d4000, 0x0000cb29, CRC(42da9594) SHA1(d9b7ae569adf438608f6a47d84913329bc7664f6))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x006e1000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00702000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x0082e000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00995000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00998000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x009b5000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00a20000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00a36000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00a3d000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00a5a000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00a6d000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00a71000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00a84000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00ad0000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00b49000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00ba7000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00c9a000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00cc2000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00cf3000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d0b000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d10000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00d48000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e0e000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e0f000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e13000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(jb60, 111h, "James Bond 007 60th Anniversary (Limited Edition 1.11.0)", 2022, "Stern", spike2_800, 0)

/*-------------------------------------------------------------------
/ James Bond 007 (Stern, 2022) - Premium / Limited Edition
/ Not the 60th Anniversary (jb60: another playfield and cabinet). One code for the Premium and the
/ LE (folder james_bond_le; the Pro has its own, james_bond_pro). Numbered as Foo Fighters: coins
/ 106 (left), 107 (right), 108 (center), 109 (fourth; fifth 110, sixth 112), start 103,
/ tournament 104, the Action Button 100, ticket notch 113, tilt 111, slam 114; the CPU board's
/ 1001-1024, interlock 1024. An upper left flipper on the left button's second leaf (13, EOS 23,
/ coil 8). Six balls. Boards: cabinet (1), QR scanner (4), lower playfield and playfield (8, 9).
/ The jetpack's motor is the playfield board's motor channel (Motor A, mech 0), homed toward
/ JETPACK HOME OPTO (80); its encoder optos (81, 82) are the table's to pulse as it turns. Lamps
/ to 186 (the shooter lane's lights, 185-186, are the cabinet board's) and the backbox speaker
/ lights 520-588 (node 7, an optional board fitted here); the topper (node 12, optional) is
/ fitted too: lamps 200-514, 105 RGB lights. 8.4 GB in 5069
/ files, 44 of them ROMs: jb007_106h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(jb007, "james_bond_le", 588, FLIP_L | FLIP_UL, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 0, 23, 0, 106, 107, 108, 109, 111, 114), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(jb007_106h)
  ROM_REGION(0x0103c000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(ea75d68e) SHA1(b98a516871f15b185493efacb06c6ecdabce2614))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(de55853b) SHA1(166ef69769abcfcc969c04ce48ae299558cf5b5d))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(d0dc6a7e) SHA1(36df12e50f0209acc625fbf25d033e3e72303624))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(598b66f0) SHA1(67510104d8644f4f9769ab7070ab8fe8daafdb1e))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(fa24c456) SHA1(363b1d9d024a4178dbfdc788db82f3df8beb7cc6))
    ROM_LOAD("game", 0x00071000, 0x0080bc60, CRC(a3d8cd9c) SHA1(0e9d539aa6a2496469b638ba12191075f79fcef3))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x0087d000, 0x00009e0c, CRC(6a677ffb) SHA1(4ea3bb1e78197c1a085caf2ed0f42197151bce81))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00887000, 0x000092c8, CRC(057deec0) SHA1(4c7e8b913c22e43885393c7cab4f97dffd453d27))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00891000, 0x0000bfe5, CRC(4dc4abe1) SHA1(b59ae8373abc0697f8592c8a6bff58302a2258a7))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x0089d000, 0x00008784, CRC(c67562f6) SHA1(4dd286b76432d2350700903409b544774400e5d6))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x008a6000, 0x00009e0c, CRC(385534fc) SHA1(50a1cb6e4c6a36ecc080f567a7a89100b3deb275))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x008b0000, 0x00008784, CRC(aacd95e6) SHA1(370a743b1d7c997b2cae559b90feb149724e2baf))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x008b9000, 0x00008784, CRC(fe4e5650) SHA1(03a45dbb6ce36a35d3fbe57a42959007149e3621))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x008c2000, 0x00008784, CRC(e62c297c) SHA1(c315468b4f6ed6d3749f58b572709eef92d11b9d))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x008cb000, 0x00011a12, CRC(0a81644d) SHA1(7e8f48bfcc6868b725b2152481ab0078529b3acd))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x008dd000, 0x000092c8, CRC(777a8771) SHA1(805e5322c14ebcf6291f26e118b1a032e6f8b114))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x008e7000, 0x0000a950, CRC(a251f560) SHA1(9bbac2bea864cf0b845a1a0f53460fcca83dbe4c))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x008f2000, 0x00009e0c, CRC(a068a551) SHA1(dab8cdc4ae63364ff72e0000e4287fc53b1ad968))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x008fc000, 0x0000cb29, CRC(c2dc8b5f) SHA1(38bc97afd35c2db077e298dc030192466cdf6f07))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00909000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0092a000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00a56000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00bbd000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00bc0000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00bdd000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00c48000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00c5e000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00c65000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00c82000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00c95000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00c99000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00cac000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00cf8000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00d71000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00dcf000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00ec2000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00eea000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00f1b000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00f33000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00f38000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00f70000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x01036000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x01037000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x0103b000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(jb007, 106h, "James Bond 007 (Limited Edition 1.06.0)", 2022, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ James Bond 007 (Stern, 2022) - Pro
/ Its own program and conagent (folder james_bond_pro; it calls itself JAMES BOND PRO and has the
/ alert "PRE/LE CODE PRESENT ON PRO GAME"); the other 42 ROMs, the root files and the
/ kernel are the Premium/LE's. The LE's cabinet numbers, upper left flipper (13, EOS 23, coil 8) and
/ boards, without the jetpack (no motor channel or mech; no magnet, 16, or JETPACK HOME and ENCODER
/ OPTOs, 80-82), the rocket's VUK and lock (coils 17, 21; switches 57-60), the back ramp up post (12),
/ the center lane diverter (15; its EOS, 61, is still listed) and the tank hood target (73, lamp 99).
/ Its pops have a coil each (Left 23, Right 24: one coil on the LE) and DB5 Roof Open Virtual is 28
/ (31 on the LE). Six balls. 18 coils, 100 switches, 513 LED channels, lamps to 186, the speaker lights and
/ the topper's as the LE's. The set is named as upstream's are: a Limited Edition with h (jb007_106h), the Pro without. 8.4 GB in 5069 files,
/ 44 of them ROMs: jb007_106/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(jb007_106, "james_bond_pro", 588, FLIP_L | FLIP_UL, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 0, 23, 0, 106, 107, 108, 109, 111, 114), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(jb007_106)
  ROM_REGION(0x01036000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(ea75d68e) SHA1(b98a516871f15b185493efacb06c6ecdabce2614))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(de55853b) SHA1(166ef69769abcfcc969c04ce48ae299558cf5b5d))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(d0dc6a7e) SHA1(36df12e50f0209acc625fbf25d033e3e72303624))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(598b66f0) SHA1(67510104d8644f4f9769ab7070ab8fe8daafdb1e))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(19e0760b) SHA1(e2f1856a1076c1e6865a5103c47e3791d68efa05))
    ROM_LOAD("game", 0x00071000, 0x008054d0, CRC(6821fb67) SHA1(c4fbdfa65b4ca13888b93384c04b0c2fdc49e986))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00877000, 0x00009e0c, CRC(6a677ffb) SHA1(4ea3bb1e78197c1a085caf2ed0f42197151bce81))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00881000, 0x000092c8, CRC(057deec0) SHA1(4c7e8b913c22e43885393c7cab4f97dffd453d27))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x0088b000, 0x0000bfe5, CRC(4dc4abe1) SHA1(b59ae8373abc0697f8592c8a6bff58302a2258a7))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00897000, 0x00008784, CRC(c67562f6) SHA1(4dd286b76432d2350700903409b544774400e5d6))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x008a0000, 0x00009e0c, CRC(385534fc) SHA1(50a1cb6e4c6a36ecc080f567a7a89100b3deb275))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x008aa000, 0x00008784, CRC(aacd95e6) SHA1(370a743b1d7c997b2cae559b90feb149724e2baf))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x008b3000, 0x00008784, CRC(fe4e5650) SHA1(03a45dbb6ce36a35d3fbe57a42959007149e3621))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x008bc000, 0x00008784, CRC(e62c297c) SHA1(c315468b4f6ed6d3749f58b572709eef92d11b9d))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x008c5000, 0x00011a12, CRC(0a81644d) SHA1(7e8f48bfcc6868b725b2152481ab0078529b3acd))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x008d7000, 0x000092c8, CRC(777a8771) SHA1(805e5322c14ebcf6291f26e118b1a032e6f8b114))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x008e1000, 0x0000a950, CRC(a251f560) SHA1(9bbac2bea864cf0b845a1a0f53460fcca83dbe4c))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x008ec000, 0x00009e0c, CRC(a068a551) SHA1(dab8cdc4ae63364ff72e0000e4287fc53b1ad968))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x008f6000, 0x0000cb29, CRC(c2dc8b5f) SHA1(38bc97afd35c2db077e298dc030192466cdf6f07))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00903000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00924000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00a50000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00bb7000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00bba000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00bd7000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00c42000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00c58000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00c5f000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00c7c000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00c8f000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00c93000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00ca6000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00cf2000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00d6b000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00dc9000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00ebc000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00ee4000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00f15000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00f2d000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00f32000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00f6a000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x01030000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x01031000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x01035000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(jb007_106, "James Bond 007 (Pro 1.06.0)", 2022, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ King Kong: Myth of Terror Island (Stern, 2025) - Limited Edition
/ Deadpool's SDK, system 2.7.0; the cabinet numbered as Dungeons & Dragons' (coins 96-99, start
/ 93, tilt 101, slam 104, Action Button 90; the CPU board's 1001 on, interlock 1024). Upper left
/ and right flippers (buttons 13, 14; EOS 23, 24; coils 8, 9). The Kong figure moves on three
/ servos (coils 24-26, on the Kong SPI Board, node 10). The backbox speaker lights are lamps
/ 220-288 (node 7) and the cabinet lights 600-887 (node 2), both optional boards fitted here; the
/ topper is two optional boards too, both fitted: node 12 lamps 300-527, node 13 a small Kong on three
/ servos (coils 40-42, PinMAME's 54-56); with it the game has a mode of its own. 3.8 GB in 1331 files, 44 of them ROMs: kkong_097h/ or
/ a zip
/-------------------------------------------------------------------*/
SPIKE2_INIT(kkong, "king_kong_le", 887, FLIP_L | FLIP_UL | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 14, 23, 24, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(2) | SPIKE2_BOARD(7) | SPIKE2_BOARD(12) | SPIKE2_BOARD(13))
ROM_START(kkong_097h)
  ROM_REGION(0x010b8000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(1104cf68) SHA1(eb01d7743870ff6999358aa6649a369d7bc11d4d))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(4c041f59) SHA1(663a91eaad473bbb8a1f7b5e03b84ec7f9f0753f))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(14a77419) SHA1(24317fd0ef472cee8c221f0b03be660f0ec4a9cb))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(7b04be8c) SHA1(23527a60fe639ccc6efa1ee842a41752646bf5c0))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(1642325b) SHA1(8cafc7ba887124ad63902c84dfe113931f9ec594))
    ROM_LOAD("game", 0x00071000, 0x0088711c, CRC(87b9bc1c) SHA1(034964e23f5e94a4f48e0f1e0a448834c4c4cc9c))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x008f9000, 0x00009e0c, CRC(e2a28d1a) SHA1(6d59cea1f810872de6653f6a636897cb57b9d6a6))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00903000, 0x000092c8, CRC(554ea166) SHA1(92c078190bb05df9517f1af0d058ecbc0449eef8))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x0090d000, 0x0000bfe5, CRC(89d101bc) SHA1(605afcfbb83455726f4434b3accd87b381cd0791))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00919000, 0x00008784, CRC(3dae106e) SHA1(e96d096b89aea79500ea20761b702e4418100a52))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x00922000, 0x00009e0c, CRC(0884780e) SHA1(f68c7e1fa7b00ef17f01007d546a2403f287961b))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x0092c000, 0x00008784, CRC(516ec2f7) SHA1(2a18b798a03d80a405bb385884c58541e623453a))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x00935000, 0x00008784, CRC(46abadd9) SHA1(24678740aa13a2da6a882cb35b2e27fb24cd4ae5))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x0093e000, 0x00008784, CRC(4634fc0d) SHA1(17ea5a7b73576cac103887a147aea1a79746a764))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x00947000, 0x00011a12, CRC(81d23c58) SHA1(ed53b466c37816908dce97959ae2db7398125ebc))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x00959000, 0x000092c8, CRC(d601b4b9) SHA1(24f5d61e807172e0feea902f06623aa4206c76ab))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x00963000, 0x0000a950, CRC(d661b4f3) SHA1(26afa0f7ecedd6c964709a45147e7d7f6cb77333))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x0096e000, 0x00009e0c, CRC(b935e435) SHA1(a6f2cbf11a8eb7090d23f027dd0a61050d0ef4e8))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x00978000, 0x0000cb29, CRC(f7f97797) SHA1(d4e52cd5c49ef046f5726199ad52eab5365391be))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00985000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x009a6000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00ad2000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00c39000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00c3c000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00c59000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00cc4000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00cda000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00ce1000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00cfe000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00d11000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00d15000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00d28000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00d74000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00ded000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00e4b000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00f3e000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00f66000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00f97000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00faf000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00fb4000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00fec000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x010b2000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x010b3000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x010b7000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(kkong, 097h, "King Kong: Myth of Terror Island (Limited Edition 0.97.0)", 2025, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ King Kong 1.00.0: 0.97's switches, coils and LEDs (the game's device tables, harness), boards
/ (1, 4, 8, 9, 10) and root files, system 2.7.0; its own program and conagent; node firmware
/ 1.42. 3.9 GB in 1366 files, 44 of them ROMs: kkong_100h/ or a zip
/-------------------------------------------------------------------*/
ROM_START(kkong_100h)
  ROM_REGION(0x010b6000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_42_0.hex", 0x00000000, 0x00010ec1, CRC(1292e5eb) SHA1(7b03fdd0065d4a6b413bb567a900844f5cfc7300))
    ROM_LOAD("coil4node-LPC1112_101-1_42_0.hex", 0x00011000, 0x00008784, CRC(079eb893) SHA1(d931c5bf11033938287af253801f6b053b2e4287))
    ROM_LOAD("coil4node-LPC1112_201-1_42_0.hex", 0x0001a000, 0x00008784, CRC(247d47ed) SHA1(4a9a328acaaff7280a417a43dbd28b1b284935c7))
    ROM_LOAD("coil4node-LPC1313-1_42_0.hex", 0x00023000, 0x00010ec1, CRC(dfffbd24) SHA1(340769baa03d3ab46df6fd10ff3dff9579434747))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(b4cad678) SHA1(346f4e3ef4bf9da8e3f27d5fc0eea4162c9a42bb))
    ROM_LOAD("game", 0x00071000, 0x00885e0c, CRC(7de32cc9) SHA1(b802cc60a4171798fcea3aa9bc762f8ac68dcd42))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_42_0.hex", 0x008f7000, 0x00009e0c, CRC(1c97f8ee) SHA1(719411dd7454687a3435ae584b57262c2c07749d))
    ROM_LOAD("hdminode-LPC1313-1_42_0.hex", 0x00901000, 0x000092c8, CRC(56c4aba9) SHA1(870876715a82a72df42c97c7abcbfaf54cbbeae3))
    ROM_LOAD("lcdnode-LPC1113_302-1_42_0.hex", 0x0090b000, 0x0000bfe5, CRC(b7e1212c) SHA1(c589e83eb4184406e4c62b949826f4e96f0df878))
    ROM_LOAD("magsensornode-LPC812-1_42_0.hex", 0x00917000, 0x00008784, CRC(310da08f) SHA1(2b6758b01cbf25cfe1d7dee31a93b320aff5907c))
    ROM_LOAD("node4-LPC1124_303-1_42_0.hex", 0x00920000, 0x00009e0c, CRC(32fda302) SHA1(ae7841a41941d11283c090c43696cf8bf7be79de))
    ROM_LOAD("node4-LPC812-1_42_0.hex", 0x0092a000, 0x00008784, CRC(0691885a) SHA1(98a25410688e9ef4244ee7b6c20241e60fdc7620))
    ROM_LOAD("pinnode-LPC1112_101-1_42_0.hex", 0x00933000, 0x00008784, CRC(41a3daa2) SHA1(4bd1115f8162651bf61a1fcfbbbc0413d910cbf0))
    ROM_LOAD("pinnode-LPC1112_201-1_42_0.hex", 0x0093c000, 0x00008784, CRC(8c192093) SHA1(e087597d379299e7f162da29a37fa03df20bded4))
    ROM_LOAD("pinnode-LPC1313-1_42_0.hex", 0x00945000, 0x00011a12, CRC(34589f49) SHA1(7efd8c46c46eade3398f8dc50763428c9aae03c2))
    ROM_LOAD("tmc2590node-LPC1313-1_42_0.hex", 0x00957000, 0x000092c8, CRC(b1a2e04f) SHA1(789953a7ab1186e882a98241800213b6e50d1b6e))
    ROM_LOAD("tmc5041node-LPC1313-1_42_0.hex", 0x00961000, 0x0000a950, CRC(555962fa) SHA1(4d1039234c3abfd2de930ba295603707d471b13c))
    ROM_LOAD("ws2812node-LPC1313-1_42_0.hex", 0x0096c000, 0x00009e0c, CRC(e1a1adc3) SHA1(fecd64c6eb4e346c541d2ca89a445679b9d377d1))
    ROM_LOAD("ws2812pinnode-LPC1313-1_42_0.hex", 0x00976000, 0x0000cb29, CRC(43e30fb6) SHA1(bd4f0ccbe84c2975c3083ae6c70b2bb7522c0cf8))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00983000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x009a4000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00ad0000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00c37000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00c3a000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00c57000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00cc2000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00cd8000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00cdf000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00cfc000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00d0f000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00d13000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00d26000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00d72000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00deb000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00e49000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00f3c000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00f64000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00f95000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00fad000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00fb2000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00fea000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x010b0000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x010b1000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x010b5000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(kkong, 100h, 097h, "King Kong: Myth of Terror Island (Limited Edition 1.00.0)", 2025, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ King Kong 1.01.0: 1.00's switches, coils and LEDs (the game's device tables, harness), boards
/ (1, 4, 8, 9, 10), root files and kernel, system 2.7.0; its own program and conagent, and its node
/ firmware files issued again (1.42, the same sizes, every record changed). 3.9 GB in 1366 files,
/ 44 of them ROMs: kkong_101h/ or a zip
/-------------------------------------------------------------------*/
ROM_START(kkong_101h)
  ROM_REGION(0x010bb000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_42_0.hex", 0x00000000, 0x00010ec1, CRC(96efa0e6) SHA1(11f50cd3db41fe7814177aee34bf7291c9e36171))
    ROM_LOAD("coil4node-LPC1112_101-1_42_0.hex", 0x00011000, 0x00008784, CRC(ccfc6387) SHA1(1e754bc7c38e7c7615d711850755cf2dd7966809))
    ROM_LOAD("coil4node-LPC1112_201-1_42_0.hex", 0x0001a000, 0x00008784, CRC(d4fbabee) SHA1(2a06162193a554ff3952905e336bba8476bbc993))
    ROM_LOAD("coil4node-LPC1313-1_42_0.hex", 0x00023000, 0x00010ec1, CRC(c6202ef5) SHA1(3c17d419c173abdf7a1eac908b78b06b419a57e5))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(5b46dd71) SHA1(cd29fd4d87ca699e2209547c3cc2d11dd5a5a4cb))
    ROM_LOAD("game", 0x00071000, 0x0088a8bc, CRC(c0504c5d) SHA1(0f3ea471ea6cc31fad892a0bf97899a1492d7829))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_42_0.hex", 0x008fc000, 0x00009e0c, CRC(980c5f4e) SHA1(968ba8d06a65ac1fbf22a81947c15265ac1f1af9))
    ROM_LOAD("hdminode-LPC1313-1_42_0.hex", 0x00906000, 0x000092c8, CRC(c40ba883) SHA1(d6e297b05b6310d22d6284d904ef63c2aac3eca8))
    ROM_LOAD("lcdnode-LPC1113_302-1_42_0.hex", 0x00910000, 0x0000bfe5, CRC(7869e209) SHA1(c0e5e931730c077bba5dc068cc17fe0ed0f04f4f))
    ROM_LOAD("magsensornode-LPC812-1_42_0.hex", 0x0091c000, 0x00008784, CRC(9060d055) SHA1(e69de2fbb7de70c6948f9e434d9388ebe717e40b))
    ROM_LOAD("node4-LPC1124_303-1_42_0.hex", 0x00925000, 0x00009e0c, CRC(5eb1dd07) SHA1(a3cbc67a21bb62e1ad04cde76513197da04ba784))
    ROM_LOAD("node4-LPC812-1_42_0.hex", 0x0092f000, 0x00008784, CRC(5a15abd1) SHA1(5f83b38c844c60e4da719b07bb23a86920ff72d1))
    ROM_LOAD("pinnode-LPC1112_101-1_42_0.hex", 0x00938000, 0x00008784, CRC(77fbf1b3) SHA1(d1eaafd3b65d39478781e7a2ab9c8fb7eee3dff9))
    ROM_LOAD("pinnode-LPC1112_201-1_42_0.hex", 0x00941000, 0x00008784, CRC(4355b4cd) SHA1(cb57cce562fb3a20621da97c07c8f7dace75511f))
    ROM_LOAD("pinnode-LPC1313-1_42_0.hex", 0x0094a000, 0x00011a12, CRC(525810e2) SHA1(465040542d2a0c898395d4742d72e942db13d3c4))
    ROM_LOAD("tmc2590node-LPC1313-1_42_0.hex", 0x0095c000, 0x000092c8, CRC(8b506885) SHA1(23310a5f05260a0e2428fda1f51e23d8c46f4ce9))
    ROM_LOAD("tmc5041node-LPC1313-1_42_0.hex", 0x00966000, 0x0000a950, CRC(f0c1fe7c) SHA1(308053b44b94befef67369ade6f469c0ac8b56ba))
    ROM_LOAD("ws2812node-LPC1313-1_42_0.hex", 0x00971000, 0x00009e0c, CRC(f396b9e0) SHA1(6bc0eafb0d3669ea5ea4b028de2a1f71486bbddf))
    ROM_LOAD("ws2812pinnode-LPC1313-1_42_0.hex", 0x0097b000, 0x0000cb29, CRC(1ced37c7) SHA1(faf43c24b5664b1a6ecc4f3edbeee0a75ec9668c))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00988000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x009a9000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00ad5000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00c3c000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00c3f000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00c5c000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00cc7000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00cdd000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00ce4000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00d01000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00d14000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00d18000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00d2b000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00d77000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00df0000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00e4e000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00f41000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00f69000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00f9a000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00fb2000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00fb7000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00fef000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x010b5000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x010b6000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x010ba000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(kkong, 101h, 097h, "King Kong: Myth of Terror Island (Limited Edition 1.01.0)", 2025, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ King Kong 1.03.0: 1.01's switches, coils and LEDs (the game's device tables, harness), boards
/ (1, 4, 8, 9, 10), root files and kernel, system 2.7.0; its own program and conagent, and node
/ firmware 1.44 (Godzilla 1.17's sizes). 3.9 GB in 1410 files, 44 of them ROMs: kkong_103h/ or a zip
/-------------------------------------------------------------------*/
ROM_START(kkong_103h)
  ROM_REGION(0x010c6000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_44_0.hex", 0x00000000, 0x00010ec1, CRC(9aeda38e) SHA1(591f2ffa5b9aa16183315803514e93ade260a7c2))
    ROM_LOAD("coil4node-LPC1112_101-1_44_0.hex", 0x00011000, 0x00008784, CRC(d805f37f) SHA1(c1509c49b4ea82a6a9a9f5fea8611f5d88bf436e))
    ROM_LOAD("coil4node-LPC1112_201-1_44_0.hex", 0x0001a000, 0x00008784, CRC(2b530d51) SHA1(c91a6edae443214f2cee67baefc996221d5bb01c))
    ROM_LOAD("coil4node-LPC1313-1_44_0.hex", 0x00023000, 0x00010ec1, CRC(433da3e5) SHA1(d8b416a962bfddd77c19b0f558348f938c8c9d52))
    ROM_LOAD("conagent", 0x00034000, 0x0003e9cc, CRC(934dcf8f) SHA1(554865a3dd4a2a0c3acc282a15c586948b8f33dd))
    ROM_LOAD("game", 0x00073000, 0x008937d4, CRC(5799f520) SHA1(a020bc43e12daec91095062c7b23e27b2a6fab38))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_44_0.hex", 0x00907000, 0x00009e0c, CRC(2d17c26c) SHA1(83e9365fc6fe87434e98b4a1e9718682b0c6d28c))
    ROM_LOAD("hdminode-LPC1313-1_44_0.hex", 0x00911000, 0x000092c8, CRC(d187bad1) SHA1(01f9fc0e1ef87d4b403957e71797ad234fa30bf3))
    ROM_LOAD("lcdnode-LPC1113_302-1_44_0.hex", 0x0091b000, 0x0000bfe5, CRC(00f491c6) SHA1(68a480000f1b941c8ff2a1bd0a42802bc920d3a2))
    ROM_LOAD("magsensornode-LPC812-1_44_0.hex", 0x00927000, 0x00008784, CRC(7fb0ced9) SHA1(080c7e7fd19e103f6540ffab0bd8bcdea147866f))
    ROM_LOAD("node4-LPC1124_303-1_44_0.hex", 0x00930000, 0x00009e0c, CRC(5c1c0f9f) SHA1(b31c77588e4accb3ec378fdc6815c6968422722c))
    ROM_LOAD("node4-LPC812-1_44_0.hex", 0x0093a000, 0x00008784, CRC(f6f755bf) SHA1(8ade7ba0d28970b757182cd52ced8b1ae2a2dd2c))
    ROM_LOAD("pinnode-LPC1112_101-1_44_0.hex", 0x00943000, 0x00008784, CRC(bb559fb2) SHA1(0df45e58bc4b975141cff4bd2e7fe649876fa2d3))
    ROM_LOAD("pinnode-LPC1112_201-1_44_0.hex", 0x0094c000, 0x00008784, CRC(05b0dab4) SHA1(130f83d81c9ff9a2d8b4a3c3e743b26c23d20f82))
    ROM_LOAD("pinnode-LPC1313-1_44_0.hex", 0x00955000, 0x00011a12, CRC(a386a51e) SHA1(c32e13b95634050f2bfc1db97433f7067a2cbad4))
    ROM_LOAD("tmc2590node-LPC1313-1_44_0.hex", 0x00967000, 0x000092c8, CRC(95d953e1) SHA1(6eb7bfc83b8371573f8133cb6a3c37f4edaceb2f))
    ROM_LOAD("tmc5041node-LPC1313-1_44_0.hex", 0x00971000, 0x0000a950, CRC(59fe1c15) SHA1(79d94a2421f44b373ce33b938d0f1242c714d0f6))
    ROM_LOAD("ws2812node-LPC1313-1_44_0.hex", 0x0097c000, 0x00009e0c, CRC(c524035c) SHA1(279f3d634ee487169d762f703a42c8278b123fd9))
    ROM_LOAD("ws2812pinnode-LPC1313-1_44_0.hex", 0x00986000, 0x0000cb29, CRC(d7b07846) SHA1(d9b2d594fd5c51e6da1002dd5390183d90736a5f))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00993000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x009b4000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00ae0000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00c47000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00c4a000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00c67000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00cd2000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00ce8000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00cef000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00d0c000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00d1f000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00d23000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00d36000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00d82000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00dfb000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00e59000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00f4c000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00f74000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00fa5000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00fbd000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00fc2000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00ffa000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x010c0000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x010c1000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x010c5000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(kkong, 103h, 097h, "King Kong: Myth of Terror Island (Limited Edition 1.03.0)", 2025, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ King Kong: Myth of Terror Island (Stern, 2025) - Pro
/ Its own program and conagent (folder king_kong_pro; it calls itself KING KONG PRO and has the
/ alert "PRE/LE CODE PRESENT ON PRO GAME"); the other 42 ROMs (node firmware 1.42), the root files
/ and the kernel are the LE 1.01.0's. The LE's cabinet numbers, upper left and right flippers (13,
/ 14; EOS 23, 24; coils 8, 9) and LEDs, without the Kong figure (no servos, 24-26, so no Kong SPI
/ Board, node 10), the Kong Gong and its latch (17, 13), the center ramp diverter (16) and the train
/ lock (coil 20; its optos, 59 and 60). 21 coils, 102 switches, 725 LED channels, lamps to 288 and
/ the cabinet lights 600-887, boards 1, 4, 8, 9 (and 2 and 7, the cabinet and speaker lights', and 12
/ and 13, the LE's topper: 300-527, coils 40-42). The
/ set is named as upstream's are: a Limited Edition with h (kkong_101h), the Pro without. 3.9 GB in
/ 1366 files, 44 of them ROMs: kkong_101/ or a zip
/-------------------------------------------------------------------*/
SPIKE2_INIT(kkong_101, "king_kong_pro", 887, FLIP_L | FLIP_UL | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 14, 23, 24, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(2) | SPIKE2_BOARD(7) | SPIKE2_BOARD(12) | SPIKE2_BOARD(13))
ROM_START(kkong_101)
  ROM_REGION(0x010ab000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_42_0.hex", 0x00000000, 0x00010ec1, CRC(96efa0e6) SHA1(11f50cd3db41fe7814177aee34bf7291c9e36171))
    ROM_LOAD("coil4node-LPC1112_101-1_42_0.hex", 0x00011000, 0x00008784, CRC(ccfc6387) SHA1(1e754bc7c38e7c7615d711850755cf2dd7966809))
    ROM_LOAD("coil4node-LPC1112_201-1_42_0.hex", 0x0001a000, 0x00008784, CRC(d4fbabee) SHA1(2a06162193a554ff3952905e336bba8476bbc993))
    ROM_LOAD("coil4node-LPC1313-1_42_0.hex", 0x00023000, 0x00010ec1, CRC(c6202ef5) SHA1(3c17d419c173abdf7a1eac908b78b06b419a57e5))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(785266b4) SHA1(9278184a3dfccceb1634bedc0e3e64c97aff7a21))
    ROM_LOAD("game", 0x00071000, 0x0087a3d0, CRC(05ab512c) SHA1(3b45f788181c28ee754409ba33609947b23d24b1))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_42_0.hex", 0x008ec000, 0x00009e0c, CRC(980c5f4e) SHA1(968ba8d06a65ac1fbf22a81947c15265ac1f1af9))
    ROM_LOAD("hdminode-LPC1313-1_42_0.hex", 0x008f6000, 0x000092c8, CRC(c40ba883) SHA1(d6e297b05b6310d22d6284d904ef63c2aac3eca8))
    ROM_LOAD("lcdnode-LPC1113_302-1_42_0.hex", 0x00900000, 0x0000bfe5, CRC(7869e209) SHA1(c0e5e931730c077bba5dc068cc17fe0ed0f04f4f))
    ROM_LOAD("magsensornode-LPC812-1_42_0.hex", 0x0090c000, 0x00008784, CRC(9060d055) SHA1(e69de2fbb7de70c6948f9e434d9388ebe717e40b))
    ROM_LOAD("node4-LPC1124_303-1_42_0.hex", 0x00915000, 0x00009e0c, CRC(5eb1dd07) SHA1(a3cbc67a21bb62e1ad04cde76513197da04ba784))
    ROM_LOAD("node4-LPC812-1_42_0.hex", 0x0091f000, 0x00008784, CRC(5a15abd1) SHA1(5f83b38c844c60e4da719b07bb23a86920ff72d1))
    ROM_LOAD("pinnode-LPC1112_101-1_42_0.hex", 0x00928000, 0x00008784, CRC(77fbf1b3) SHA1(d1eaafd3b65d39478781e7a2ab9c8fb7eee3dff9))
    ROM_LOAD("pinnode-LPC1112_201-1_42_0.hex", 0x00931000, 0x00008784, CRC(4355b4cd) SHA1(cb57cce562fb3a20621da97c07c8f7dace75511f))
    ROM_LOAD("pinnode-LPC1313-1_42_0.hex", 0x0093a000, 0x00011a12, CRC(525810e2) SHA1(465040542d2a0c898395d4742d72e942db13d3c4))
    ROM_LOAD("tmc2590node-LPC1313-1_42_0.hex", 0x0094c000, 0x000092c8, CRC(8b506885) SHA1(23310a5f05260a0e2428fda1f51e23d8c46f4ce9))
    ROM_LOAD("tmc5041node-LPC1313-1_42_0.hex", 0x00956000, 0x0000a950, CRC(f0c1fe7c) SHA1(308053b44b94befef67369ade6f469c0ac8b56ba))
    ROM_LOAD("ws2812node-LPC1313-1_42_0.hex", 0x00961000, 0x00009e0c, CRC(f396b9e0) SHA1(6bc0eafb0d3669ea5ea4b028de2a1f71486bbddf))
    ROM_LOAD("ws2812pinnode-LPC1313-1_42_0.hex", 0x0096b000, 0x0000cb29, CRC(1ced37c7) SHA1(faf43c24b5664b1a6ecc4f3edbeee0a75ec9668c))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00978000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00999000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00ac5000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00c2c000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00c2f000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00c4c000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00cb7000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00ccd000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00cd4000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00cf1000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00d04000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00d08000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00d1b000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00d67000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00de0000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00e3e000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00f31000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00f59000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00f8a000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00fa2000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00fa7000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00fdf000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x010a5000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x010a6000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x010aa000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(kkong_101, "King Kong: Myth of Terror Island (Pro 1.01.0)", 2025, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ King Kong 1.03.0 - Pro: 1.01's switches, coils and LEDs (the game's device tables, line for line;
/ boards 1, 4, 8, 9: no Kong figure), the LE 1.03.0's root files, kernel and node firmware 1.44;
/ its own program and conagent. 3.9 GB in 1410 files, 44 of them ROMs: kkong_103/ or a zip. 1.01's
/ cabinet lights 600-887 and speaker lights too (nodes 2 and 7)
/-------------------------------------------------------------------*/
SPIKE2_INIT(kkong_103, "king_kong_pro", 887, FLIP_L | FLIP_UL | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 14, 23, 24, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(2) | SPIKE2_BOARD(7) | SPIKE2_BOARD(12) | SPIKE2_BOARD(13))
ROM_START(kkong_103)
  ROM_REGION(0x010b0000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_44_0.hex", 0x00000000, 0x00010ec1, CRC(9aeda38e) SHA1(591f2ffa5b9aa16183315803514e93ade260a7c2))
    ROM_LOAD("coil4node-LPC1112_101-1_44_0.hex", 0x00011000, 0x00008784, CRC(d805f37f) SHA1(c1509c49b4ea82a6a9a9f5fea8611f5d88bf436e))
    ROM_LOAD("coil4node-LPC1112_201-1_44_0.hex", 0x0001a000, 0x00008784, CRC(2b530d51) SHA1(c91a6edae443214f2cee67baefc996221d5bb01c))
    ROM_LOAD("coil4node-LPC1313-1_44_0.hex", 0x00023000, 0x00010ec1, CRC(433da3e5) SHA1(d8b416a962bfddd77c19b0f558348f938c8c9d52))
    ROM_LOAD("conagent", 0x00034000, 0x0003e9cc, CRC(607f988d) SHA1(6ab56b956919632ddccab5a93078c9dacea9dd34))
    ROM_LOAD("game", 0x00073000, 0x0087d8c8, CRC(398215bf) SHA1(1badb67b737845eae730d77d1f723e0e25c4aa11))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_44_0.hex", 0x008f1000, 0x00009e0c, CRC(2d17c26c) SHA1(83e9365fc6fe87434e98b4a1e9718682b0c6d28c))
    ROM_LOAD("hdminode-LPC1313-1_44_0.hex", 0x008fb000, 0x000092c8, CRC(d187bad1) SHA1(01f9fc0e1ef87d4b403957e71797ad234fa30bf3))
    ROM_LOAD("lcdnode-LPC1113_302-1_44_0.hex", 0x00905000, 0x0000bfe5, CRC(00f491c6) SHA1(68a480000f1b941c8ff2a1bd0a42802bc920d3a2))
    ROM_LOAD("magsensornode-LPC812-1_44_0.hex", 0x00911000, 0x00008784, CRC(7fb0ced9) SHA1(080c7e7fd19e103f6540ffab0bd8bcdea147866f))
    ROM_LOAD("node4-LPC1124_303-1_44_0.hex", 0x0091a000, 0x00009e0c, CRC(5c1c0f9f) SHA1(b31c77588e4accb3ec378fdc6815c6968422722c))
    ROM_LOAD("node4-LPC812-1_44_0.hex", 0x00924000, 0x00008784, CRC(f6f755bf) SHA1(8ade7ba0d28970b757182cd52ced8b1ae2a2dd2c))
    ROM_LOAD("pinnode-LPC1112_101-1_44_0.hex", 0x0092d000, 0x00008784, CRC(bb559fb2) SHA1(0df45e58bc4b975141cff4bd2e7fe649876fa2d3))
    ROM_LOAD("pinnode-LPC1112_201-1_44_0.hex", 0x00936000, 0x00008784, CRC(05b0dab4) SHA1(130f83d81c9ff9a2d8b4a3c3e743b26c23d20f82))
    ROM_LOAD("pinnode-LPC1313-1_44_0.hex", 0x0093f000, 0x00011a12, CRC(a386a51e) SHA1(c32e13b95634050f2bfc1db97433f7067a2cbad4))
    ROM_LOAD("tmc2590node-LPC1313-1_44_0.hex", 0x00951000, 0x000092c8, CRC(95d953e1) SHA1(6eb7bfc83b8371573f8133cb6a3c37f4edaceb2f))
    ROM_LOAD("tmc5041node-LPC1313-1_44_0.hex", 0x0095b000, 0x0000a950, CRC(59fe1c15) SHA1(79d94a2421f44b373ce33b938d0f1242c714d0f6))
    ROM_LOAD("ws2812node-LPC1313-1_44_0.hex", 0x00966000, 0x00009e0c, CRC(c524035c) SHA1(279f3d634ee487169d762f703a42c8278b123fd9))
    ROM_LOAD("ws2812pinnode-LPC1313-1_44_0.hex", 0x00970000, 0x0000cb29, CRC(d7b07846) SHA1(d9b2d594fd5c51e6da1002dd5390183d90736a5f))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0097d000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0099e000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00aca000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00c31000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00c34000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00c51000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00cbc000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00cd2000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00cd9000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00cf6000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00d09000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00d0d000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00d20000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00d6c000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00de5000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00e43000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00f36000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00f5e000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00f8f000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00fa7000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00fac000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00fe4000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x010aa000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x010ab000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x010af000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEFNV(kkong_103, kkong_101, "King Kong: Myth of Terror Island (Pro 1.03.0)", 2025, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Jurassic Park (Stern, 2019) - Limited Edition
/ The CPU board's switches from 101, as Aerosmith's (the coin door interlock is 125); an upper right
/ flipper on the right button's second leaf (14, EOS 24; coil 9); the Action Button (70) on the
/ lockdown bar. The T-Rex runs on the upper playfield's pinnode (node 9) itself: its sweep is the
/ board's own stepper (200 steps a turn through a crank, Stepper Home at the middle) and its head's
/ tilt a motor channel run until T-Rex Up / Mid / Down - PinMAME's mechs 0 (the tilt's drive, -1 up,
/ +1 down) and 1 (the sweep's position in steps); the table moves the head and closes those switches.
/ The topper (node 12, optional) is fitted: lamps 200-226; with it the game collects its letters for
/ GOAT Mania. The set: jpark_116h/ or jpark_116h.zip, 2.9 GB in 644 files, 44 of them ROMs, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(jpark, "jurassic_park_le", 295, FLIP_L | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 14, 0, 24, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(jpark_116h)
  ROM_REGION(0x00f4e000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(d1e65858) SHA1(a16a775a5e450c37c6206c7fa7bca98f084a9d3c))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(caf83e91) SHA1(07d3b3b9c8edc2dda83092b2e261883306fd0b9d))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(0548c3bc) SHA1(f8b34b924c0bc633d685880be10b55c6834c6b04))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(c234f622) SHA1(3da66c7fbcfa1abda4ff53d7298ab613b9c43cd5))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(957b63a9) SHA1(885cc8be1a317139d72e2271afd27e473da439f4))
    ROM_LOAD("game", 0x00071000, 0x0071d3dc, CRC(fd83b289) SHA1(a55d58f0c6591d2b7664ce8700b7b3a9f51e2e0d))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x0078f000, 0x00009e0c, CRC(d8ef8a70) SHA1(3c73915d7e273f77e77cd28b43dd8d934e227dc0))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00799000, 0x000092c8, CRC(fa44c9a0) SHA1(fea6df2fb2c8b54adee4b75ec2789e46e54ef7df))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x007a3000, 0x0000bfe5, CRC(2922cb42) SHA1(9d4d556a80a58bac9e2286225c18af1f223d8891))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x007af000, 0x00008784, CRC(dc72333e) SHA1(8f3f733d05ef0942347863e5dba91a10e1bf5acf))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x007b8000, 0x00009e0c, CRC(70257557) SHA1(5466ebc619304fa1915a7105ebf6fe45db52a3ae))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x007c2000, 0x00008784, CRC(6c1b3567) SHA1(f244af1256b0292428703ee98c18631629226f13))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x007cb000, 0x00008784, CRC(6fc68d09) SHA1(95552e754b44f3c49fecd8b155e8759cfe626172))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x007d4000, 0x00008784, CRC(7d0bfbe9) SHA1(5115eab2c930a8cb183f4e8d60218343c453fa6f))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x007dd000, 0x00011a12, CRC(49c8d4b6) SHA1(2ab95cc905655234e73032377f6b76b6291a27ca))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x007ef000, 0x000092c8, CRC(bf8017d2) SHA1(284bf76ecf7348b02a8c8d11e2c31ba76b503ed6))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x007f9000, 0x0000a950, CRC(05770c1f) SHA1(49e9da64aa55247ce57a17b455e0f499276940a4))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00804000, 0x00009e0c, CRC(d503a4dd) SHA1(05dc4128729230498a2835188503b7e2a173dcc2))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x0080e000, 0x0000cb29, CRC(df7f811b) SHA1(0b74180c3cd63a01c68a80d85714f81bec1436cc))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0081b000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0083c000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00968000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00acf000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00ad2000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00aef000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00b5a000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00b70000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00b77000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00b94000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00ba7000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00bab000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00bbe000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00c0a000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00c83000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00ce1000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00dd4000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00dfc000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00e2d000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00e45000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00e4a000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00e82000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00f48000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00f49000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00f4d000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(jpark, 116h, "Jurassic Park (Limited Edition 1.16.0)", 2019, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Jurassic Park LE 1.16.0, unofficial director's cut MOD: a custom version of Stern's 1.16.0 with
/ changed videos: 214 LCD files of two scenes (scene.assets/2.asset/*, the scenes the 1.15.0 MOD
/ changes; other sizes than Stern's install index on the card, spk/index/jurassic_park_le-1_16_0.sidx,
/ gives them), image.bin and the program (other sizes too). The rest is Stern's 1.16.0 byte for
/ byte: the folder's other 402 files, the node firmware (1.33, 17 files), conagent, the root files
/ and the kernel. The program's device tables are 1.16's (the same switches, coils, LEDs and boards),
/ so a table made for 1.16 runs it. 2.9 GB in 644 files, 44 of them ROMs: jpark_116hc/ or a zip,
/ with boot/zImage
/-------------------------------------------------------------------*/
ROM_START(jpark_116hc)
  ROM_REGION(0x00fc0000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(d1e65858) SHA1(a16a775a5e450c37c6206c7fa7bca98f084a9d3c))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(caf83e91) SHA1(07d3b3b9c8edc2dda83092b2e261883306fd0b9d))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(0548c3bc) SHA1(f8b34b924c0bc633d685880be10b55c6834c6b04))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(c234f622) SHA1(3da66c7fbcfa1abda4ff53d7298ab613b9c43cd5))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(957b63a9) SHA1(885cc8be1a317139d72e2271afd27e473da439f4))
    ROM_LOAD("game", 0x00071000, 0x00790000, CRC(589e213d) SHA1(59043bc78a29e2174b49af87eb554167c4735275))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00801000, 0x00009e0c, CRC(d8ef8a70) SHA1(3c73915d7e273f77e77cd28b43dd8d934e227dc0))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x0080b000, 0x000092c8, CRC(fa44c9a0) SHA1(fea6df2fb2c8b54adee4b75ec2789e46e54ef7df))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00815000, 0x0000bfe5, CRC(2922cb42) SHA1(9d4d556a80a58bac9e2286225c18af1f223d8891))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00821000, 0x00008784, CRC(dc72333e) SHA1(8f3f733d05ef0942347863e5dba91a10e1bf5acf))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x0082a000, 0x00009e0c, CRC(70257557) SHA1(5466ebc619304fa1915a7105ebf6fe45db52a3ae))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00834000, 0x00008784, CRC(6c1b3567) SHA1(f244af1256b0292428703ee98c18631629226f13))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0083d000, 0x00008784, CRC(6fc68d09) SHA1(95552e754b44f3c49fecd8b155e8759cfe626172))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00846000, 0x00008784, CRC(7d0bfbe9) SHA1(5115eab2c930a8cb183f4e8d60218343c453fa6f))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0084f000, 0x00011a12, CRC(49c8d4b6) SHA1(2ab95cc905655234e73032377f6b76b6291a27ca))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x00861000, 0x000092c8, CRC(bf8017d2) SHA1(284bf76ecf7348b02a8c8d11e2c31ba76b503ed6))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0086b000, 0x0000a950, CRC(05770c1f) SHA1(49e9da64aa55247ce57a17b455e0f499276940a4))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00876000, 0x00009e0c, CRC(d503a4dd) SHA1(05dc4128729230498a2835188503b7e2a173dcc2))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x00880000, 0x0000cb29, CRC(df7f811b) SHA1(0b74180c3cd63a01c68a80d85714f81bec1436cc))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0088d000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x008ae000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x009da000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00b41000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00b44000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00b61000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00bcc000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00be2000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00be9000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00c06000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00c19000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00c1d000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00c30000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00c7c000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00cf5000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00d53000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00e46000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00e6e000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00e9f000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00eb7000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00ebc000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00ef4000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00fba000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00fbb000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00fbf000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(jpark, 116hc, 116h, "Jurassic Park (Limited Edition 1.16.0, unofficial director's cut MOD)", 2026, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Jurassic Park LE 1.15.0, unofficial custom assets MOD: a modified card
/ (jurassic_park_le-1_15_new.raw). Stern's 1.15.0 (2024-11-26; system 3.85.0 on OS 2.7.0, the
/ program built Nov 8 2024; Stern's install index on the card,
/ spk/index/jurassic_park_le-1_15_0.sidx, names its 578 files) with 213 LCD files of two scenes
/ swapped (their sizes are not the index's), the program and image.bin changed in place (their sizes
/ are the index's, their MD5s are not). 1.16's switches, coils and LEDs on the same boards and
/ channels (the game's device tables; the older SDK's names in capitals, the Action Button its
/ LOCKDOWN BUTTON), boards (1, 8, 9), root files and kernel; node firmware 1.19 (15 files, so 42
/ ROMs; 1.16: 1.33, 17). Its program has no table of the manual's coil numbers (all 0), so its 21
/ coils take 1.16's by name (spike2_coilNumbers; all named alike, on the same outputs): a table made
/ for 1.16 runs it. 2.9 GB in 578 files, 42 of them ROMs: jpark_115hc/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
ROM_START(jpark_115hc)
  ROM_REGION(0x00e89000, REGION_USER1, 0)
    ROM_LOAD("coil4node-LPC1112_101-1_19_0.hex", 0x00000000, 0x00008784, CRC(30778a56) SHA1(e587860c3c0ecb2f8cf3de273bb18228cc504de0))
    ROM_LOAD("coil4node-LPC1112_201-1_19_0.hex", 0x00009000, 0x00008784, CRC(5d4ed878) SHA1(61a09d6bbd335739f5db101b92b28fec12fe72e3))
    ROM_LOAD("coil4node-LPC1313-1_19_0.hex", 0x00012000, 0x0000f839, CRC(4e66d74e) SHA1(89c370ded18a59a02dd8554d854d43a20f1a5132))
    ROM_LOAD("conagent", 0x00022000, 0x0003ccac, CRC(21e6a76c) SHA1(d1ab787720462f7d2a1436eddec1fbcc50e5fb70))
    ROM_LOAD("game", 0x0005f000, 0x00678dc0, CRC(c6fd2336) SHA1(648f506046685ff6a2ad947aff2b34ed66673c78))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_19_0.hex", 0x006d8000, 0x00009e0c, CRC(a4579e73) SHA1(620eb46e62f0e17e6fb7a1f9f943ee349a33f3dc))
    ROM_LOAD("hdminode-LPC1313-1_19_0.hex", 0x006e2000, 0x0000b494, CRC(43bf4e7e) SHA1(c485894bea65e6b21f8da0a77e3b953c926cbd91))
    ROM_LOAD("lcdnode-LPC1113_302-1_19_0.hex", 0x006ee000, 0x0000bfe5, CRC(b99d4913) SHA1(362af9a1effa7c69639d676687aa147a4aa22a90))
    ROM_LOAD("magsensornode-LPC812-1_19_0.hex", 0x006fa000, 0x00008784, CRC(c9da3b9d) SHA1(055b47c13d4370eb422b8d5219086ab05b0717d2))
    ROM_LOAD("node4-LPC1124_303-1_19_0.hex", 0x00703000, 0x00009e0c, CRC(8459fbbe) SHA1(16a6e0b16a859e58139ecde3341555ffc3850a0b))
    ROM_LOAD("node4-LPC812-1_19_0.hex", 0x0070d000, 0x00008784, CRC(cbb8b4ee) SHA1(846cad17f363f1aab4b8306100b6317ed67e6920))
    ROM_LOAD("pinnode-LPC1112_101-1_19_0.hex", 0x00716000, 0x00008784, CRC(ec011c79) SHA1(eb6569f483b75f3893307c7d8a33cdb2bfa814da))
    ROM_LOAD("pinnode-LPC1112_201-1_19_0.hex", 0x0071f000, 0x00008784, CRC(b7855f41) SHA1(2cc8d82bcc7398946183219aad66e3b6596a058f))
    ROM_LOAD("pinnode-LPC1313-1_19_0.hex", 0x00728000, 0x0001037d, CRC(3b0205a9) SHA1(50adf814ba9fc348f51a15c395c77324fad71667))
    ROM_LOAD("tmc2590node-LPC1313-1_19_0.hex", 0x00739000, 0x00008784, CRC(9d3fff98) SHA1(590dbac9f129e57cb75acb5d1525534ee209704a))
    ROM_LOAD("tmc5041node-LPC1313-1_19_0.hex", 0x00742000, 0x00009e0c, CRC(a4168162) SHA1(768f3693e15be41d4dd32234fd17d10e823bf000))
    ROM_LOAD("ws2812node-LPC1313-1_19_0.hex", 0x0074c000, 0x00009e0c, CRC(90ba5b44) SHA1(b999482b094d7b81c113ab5e817707639692874b))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00756000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00777000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x008a3000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00a0a000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00a0d000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00a2a000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00a95000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00aab000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00ab2000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00acf000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00ae2000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00ae6000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00af9000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00b45000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00bbe000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00c1c000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00d0f000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00d37000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00d68000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d80000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d85000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00dbd000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e83000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e84000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e88000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(jpark, 115hc, 116h, "Jurassic Park (Limited Edition 1.15.0, unofficial custom assets MOD)", 2026, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Jurassic Park (Stern, 2019) - Pro
/ Its own program and conagent (folder jurassic_park_pro; it calls itself JURASSIC PARK PRO and has
/ the alert "PRE/LE CODE PRESENT ON PRO GAME"), image.bin and 18 LCD scenes; the other 42 ROMs (node
/ firmware 1.33), the root files and the kernel are the LE 1.16.0's. The LE's cabinet numbers
/ (coins 76-79, start 73, tilt 81, slam 84, Action Button 70; the CPU board from 101, interlock 125)
/ and upper right flipper (14, EOS 24; coil 9), and all its LEDs, without the T-Rex (no stepper or
/ motor channel on node 9, so no mechs; no T-Rex Up/Mid/Down, 64-66, Stepper Home 68, Mouth 67, jaw
/ 20 or mouth magnet 19), the raptor pit's motor bank and lock (coils 17, 16; Motor 1/2, 44, 45;
/ Target Motor Bank 43; Raptor Lock Opto 46), the Helicoptor Opto (30) and the Left Ramp Enter Opto
/ (58). 17 coils, 94 switches, 221 LED channels, lamps to 295 (the topper's, 12, 200-226 as the
/ LE's), boards 1, 8, 9. The set is named as
/ upstream's are: a Limited Edition with h (jpark_116h), the Pro without. 2.9 GB in 644 files, 44
/ of them ROMs: jpark_116/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(jpark_116, "jurassic_park_pro", 295, FLIP_L | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 14, 0, 24, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(jpark_116)
  ROM_REGION(0x00f3e000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(d1e65858) SHA1(a16a775a5e450c37c6206c7fa7bca98f084a9d3c))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(caf83e91) SHA1(07d3b3b9c8edc2dda83092b2e261883306fd0b9d))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(0548c3bc) SHA1(f8b34b924c0bc633d685880be10b55c6834c6b04))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(c234f622) SHA1(3da66c7fbcfa1abda4ff53d7298ab613b9c43cd5))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(96309411) SHA1(a08166ea58413806f6d85e80eade799b5a848ac7))
    ROM_LOAD("game", 0x00071000, 0x0070d8d8, CRC(f61b56f0) SHA1(9c11b4f9659fa81e6d44f4ffdf1195dd9a05d210))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x0077f000, 0x00009e0c, CRC(d8ef8a70) SHA1(3c73915d7e273f77e77cd28b43dd8d934e227dc0))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00789000, 0x000092c8, CRC(fa44c9a0) SHA1(fea6df2fb2c8b54adee4b75ec2789e46e54ef7df))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00793000, 0x0000bfe5, CRC(2922cb42) SHA1(9d4d556a80a58bac9e2286225c18af1f223d8891))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x0079f000, 0x00008784, CRC(dc72333e) SHA1(8f3f733d05ef0942347863e5dba91a10e1bf5acf))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x007a8000, 0x00009e0c, CRC(70257557) SHA1(5466ebc619304fa1915a7105ebf6fe45db52a3ae))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x007b2000, 0x00008784, CRC(6c1b3567) SHA1(f244af1256b0292428703ee98c18631629226f13))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x007bb000, 0x00008784, CRC(6fc68d09) SHA1(95552e754b44f3c49fecd8b155e8759cfe626172))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x007c4000, 0x00008784, CRC(7d0bfbe9) SHA1(5115eab2c930a8cb183f4e8d60218343c453fa6f))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x007cd000, 0x00011a12, CRC(49c8d4b6) SHA1(2ab95cc905655234e73032377f6b76b6291a27ca))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x007df000, 0x000092c8, CRC(bf8017d2) SHA1(284bf76ecf7348b02a8c8d11e2c31ba76b503ed6))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x007e9000, 0x0000a950, CRC(05770c1f) SHA1(49e9da64aa55247ce57a17b455e0f499276940a4))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x007f4000, 0x00009e0c, CRC(d503a4dd) SHA1(05dc4128729230498a2835188503b7e2a173dcc2))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x007fe000, 0x0000cb29, CRC(df7f811b) SHA1(0b74180c3cd63a01c68a80d85714f81bec1436cc))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0080b000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0082c000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00958000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00abf000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00ac2000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00adf000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00b4a000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00b60000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00b67000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00b84000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00b97000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00b9b000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00bae000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00bfa000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00c73000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00cd1000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00dc4000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00dec000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00e1d000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00e35000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00e3a000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00e72000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00f38000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00f39000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00f3d000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(jpark_116, "Jurassic Park (Pro 1.16.0)", 2019, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Jurassic Park (Stern, 2021) - Home Edition
/ Its own machine and program (folder jurassic_park_the_pin; it calls itself JURASSIC PARK PIN, its
/ card's notes JURASSIC PARK HOME EDITION; 1.1 in October 2021), so its own entry, as the Pro's: an
/ 800x480 LCD (machine driver spike2_800, as Bond 60th's); one playfield board (node 8) besides the
/ CPU board - no cabinet board, no upper playfield board; the QR scanner (4) and the topper (12:
/ lights 200-221) optional. Its own numbers:
/ no coin switches (free play), START 66, Tilt Pendulum 68, no slam tilt, the CPU board's 101 on
/ (interlock 124; Headphone Detect 117, Volume Encoder 119/120), flipper buttons 8 and 10 (EOS 9,
/ 11; coils 3, 4), no upper flipper. 9 coils: trough 1, auto plunger 2, control gate 5, T-Rex 7 (a
/ coil: no stepper or motor, so no mechs), the pops 8 and the slings 10 one coil each, 3-bank reset
/ 9. 79 switches (trough 6-1 = 16-21, jam 22, shooter lane opto 1, slings 6/7), lights 1-98 (the
/ library takes the table naming the most different LEDs; a table of pointers names one LED 112
/ times, so counting entries left them all at 0 until 2026-11-27). The topper (node 12) is fitted:
/ lamps 200-226; with it the game has a collection over its shots, with an award. No
/ Action Button: the ball waits in the shooter lane until it leaves it (by hand; the adjustments
/ Flipper Ball Launch and Timed Plunger, off by default, fire the auto plunger). A fresh NVRAM opens
/ GAME SETUP (volume, a QR code): hold START 3 s to skip it. Root files as everyone's; Bond 60th's
/ kernel (0x5c2e70, d1f37fd2); node firmware 1.33 in the Pro's 17 file names and sizes, other bytes.
/ 0.97 GB in 858 files, 44 of them ROMs: jpark_105e/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT_LCD(jpark_105e, "jurassic_park_the_pin", 226, FLIP_L, SPIKE2_SWITCHES(8, 10, 9, 11, 0, 0, 0, 0, 0, 0, 0, 0, 68, 0), SPIKE2_BOARD(12), spike2_lcd800, 800, 480)
ROM_START(jpark_105e)
  ROM_REGION(0x00db1000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(97e1049e) SHA1(b606d4e2737227a080672d6146210433d475d758))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(fa203809) SHA1(73d413e766371e5d8521721e968cefa2ff571c93))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(8ff938cc) SHA1(340fde8f1afafa362893aff3e5e59763b85772c0))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(1c0ab6c9) SHA1(f1e6511412b90ab5f206ff8ec2420fc69ba6315b))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(be35a84f) SHA1(3ed03a2d75a2786d9408ab7e6bf9ce77fd2e03de))
    ROM_LOAD("game", 0x00071000, 0x00580870, CRC(5dd3a052) SHA1(2edcffd1f0383289f1635c98f25c0d5fe06b7655))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x005f2000, 0x00009e0c, CRC(c07bd63e) SHA1(c04d36dee6ae6f42f445f19091be4a07cb239251))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x005fc000, 0x000092c8, CRC(b0ede337) SHA1(6e8fc5526554311c2f22c8b7eb823bba1c79adb2))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00606000, 0x0000bfe5, CRC(fd999c2a) SHA1(138fdcb59f10cca8baa87cd3c944619713ad5a1b))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00612000, 0x00008784, CRC(4843c169) SHA1(f929055aa6bef6386def6a5b9537c1e7e60a1a5d))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x0061b000, 0x00009e0c, CRC(75e4feda) SHA1(68b071e4bf99e945c32b34e073ae4c901cc0afc4))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00625000, 0x00008784, CRC(45cb864c) SHA1(06891e446c7ba3477d99eab458eb6ca8c6a2dfe3))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0062e000, 0x00008784, CRC(073dfcd8) SHA1(36b666a9d11ce1dd59d517377c6a6214ca5412e1))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00637000, 0x00008784, CRC(3f9cd8a7) SHA1(f7d1da6d1f90cd34167178533bf6f5eaf5efe4ed))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x00640000, 0x00011a12, CRC(42e72e62) SHA1(41beb71a772e0b750599ea8eafb34e41b6e16dfc))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x00652000, 0x000092c8, CRC(4de1ec48) SHA1(d19f670a3d131fad69c115a186767371c6eeddcd))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0065c000, 0x0000a950, CRC(4af70d59) SHA1(10df7c3789432c364b99db282e14ed4f4cf1bd53))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00667000, 0x00009e0c, CRC(7e599aa0) SHA1(a3504f5726d7a9765c192d6afa38c927d0bfdd14))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x00671000, 0x0000cb29, CRC(f6fb62eb) SHA1(e43e105faf6a7899b22548712844604191c8be5b))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0067e000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0069f000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x007cb000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00932000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00935000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00952000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x009bd000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x009d3000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x009da000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x009f7000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00a0a000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00a0e000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00a21000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00a6d000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00ae6000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00b44000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00c37000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00c5f000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00c90000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00ca8000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00cad000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00ce5000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00dab000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00dac000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00db0000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(jpark_105e, "Jurassic Park (Home Edition 1.05.0)", 2021, "Stern", spike2_800, 0)

/*-------------------------------------------------------------------
/ Star Wars (Stern, 2017) - Limited Edition / Premium
/ Deadpool's SDK, system 2.7.0 (the card's 4.28), its cabinet numbered as Aerosmith's (coins 76-79,
/ start 73, tilt 81, slam 84, Action Button 70; the CPU board's 101 on, interlock 124). No upper
/ flipper. The Lower Playfield board's bus address carries a flag (0x408: node 8). The Death Star,
/ the TIE Fighter and the Fork Ramp's motor (LEDs 191-193) are on the playfield boards; the
/ accelerator's four magnets on the Back Panel (node 11). The backbox speaker lights are lamps
/ 220-288 (node 7, an optional board fitted here). Two toppers, both optional and both fitted (the
/ game runs them side by side): C-3PO, his head on node 13 (Up/Down 40, Left/Right 41: PinMAME's 54
/ and 55), his lamps 300-584 on node 15; R2-D2 on node 12, lamps 201-207, his head a motor the
/ library moves (mech 1) between the Away, Mid and Home optos (58-60 on Topper: 178-180 here).
/ 4.4 GB in 1303
/ files, 44 of them ROMs: swars_131h/ or a zip. The playfield mini LCD, 480x272, is the board's
/ display 2 (/dev/fb2), drawn with its own window surface: PinMAME's display 1, below the LCD
/-------------------------------------------------------------------*/
SPIKE2_INIT_LCD(swars, "star_wars_le", 584, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(7) | SPIKE2_BOARD(13) | SPIKE2_BOARD(15) | SPIKE2_BOARD(12), spike2_lcd_mini, SPIKE2_LCD_WIDTH, SPIKE2_LCD_HEIGHT)
ROM_START(swars_131h)
  ROM_REGION(0x00e94000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(b59e7f76) SHA1(0d61fc59fdc49ecaa34ae008939e651ad52c3a5d))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(17a6cbff) SHA1(ca24d7062a504766b98cd9f0a44e839a505a87fd))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(d58d2d08) SHA1(d7005fb65f8ac7c99f8caa3b79a8a6d6b8dd8000))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(bd83253d) SHA1(257bed4608640fd574013bb993556c406da7a07b))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(4d35c38a) SHA1(ddcac217fa0be098f3786e17606afa013503214b))
    ROM_LOAD("game", 0x00071000, 0x006633fc, CRC(6a3b24fa) SHA1(e73fb7c211f275eb943dd2fa4d5c17c2b8135dfe))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x006d5000, 0x00009e0c, CRC(06bbd2e8) SHA1(147c1b7d2785debb8f466d80440c724d605769df))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x006df000, 0x000092c8, CRC(c1f3a17c) SHA1(44e3219444841493c09b850afcfa58d3fe854168))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x006e9000, 0x0000bfe5, CRC(6521a900) SHA1(3d4befefb1f8acaede3d88848ed27afe1346abd0))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x006f5000, 0x00008784, CRC(56b89630) SHA1(e68e86501794aa15422abb15e6e0aa3a90c3eeae))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x006fe000, 0x00009e0c, CRC(aca0174f) SHA1(a99cf4ece9fcc61507ef0425d4f3fdc5cd061d6a))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00708000, 0x00008784, CRC(08f7a8a6) SHA1(047a0351aa8141c3755fc4b258ebc9501558e8d5))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x00711000, 0x00008784, CRC(d94958c7) SHA1(72257647f1c6d7a64ce701e8612e7c4404191ca0))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x0071a000, 0x00008784, CRC(e2bf142f) SHA1(59fd3f815184c563d74d02a9323faa2f760190fa))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x00723000, 0x00011a12, CRC(bd76a9af) SHA1(92ab8add35724f8da09f0b1824a4e7e6e7a89d33))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x00735000, 0x000092c8, CRC(7b2999df) SHA1(c6361fcd54a57f5b7b3246cd2ccb7fec54d5fbda))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0073f000, 0x0000a950, CRC(a2f3e930) SHA1(a19062a248122f2b5b6d620bda05064ac4030552))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x0074a000, 0x00009e0c, CRC(32cdf183) SHA1(5df818be31289f29a55316013077fdfeb74e297d))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x00754000, 0x0000cb29, CRC(1bfb93f1) SHA1(29f7dd11481805574a3fee52e7cfb2c3afe8cfa0))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00761000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00782000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x008ae000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00a15000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00a18000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00a35000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00aa0000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00ab6000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00abd000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00ada000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00aed000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00af1000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00b04000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00b50000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00bc9000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00c27000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00d1a000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00d42000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00d73000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d8b000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d90000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00dc8000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e8e000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e8f000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e93000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(swars, 131h, "Star Wars (Limited Edition 1.31.0)", 2017, "Stern", spike2_mini, 0)

/*-------------------------------------------------------------------
/ Star Wars (Stern, 2017) - Pro
/ Its own program and conagent (folder star_wars_pro; it calls itself STAR WARS PRO); the other 42
/ ROMs, the root files and the kernel are the LE 1.31.0's. The LE's cabinet numbers (coins 76-79,
/ start 73, tilt 81, slam 84, Action Button 70; interlock 124), two flippers and the playfield mini
/ LCD (480x272, /dev/fb2: PinMAME's display 1), on boards 1, 8, 9 and 10 (Lamps Only): no Back Panel
/ (node 11), so no accelerator (magnets 26-29, optos 64-67); no Fork Ramp (Home, Mid, Up 61-63, its
/ motor's LEDs 191-193: no mech), Outlane Gate (18), Diverter (20) or Death Star (the LE's coil 11 is
/ a Double Post here; its lights 167-169). It adds Left Loop Enter (37) and a flasher behind the
/ Death Star (182); Tatooine and Endor swap numbers (27-30, 32-35); the C-3PO topper's head is 36,
/ 37 (the LE's 40, 41; PinMAME's 54 and 55 on both). Lamps to 190, the topper's to 584. 97 switches, 22 coils, 780 LED channels. The set is named as
/ upstream's are: a Limited Edition with h (swars_131h), the Pro without. 4.4 GB in 1303 files, 44
/ of them ROMs: swars_131/ or a zip
/-------------------------------------------------------------------*/
SPIKE2_INIT_LCD(swars_131, "star_wars_pro", 584, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(7) | SPIKE2_BOARD(13) | SPIKE2_BOARD(15) | SPIKE2_BOARD(12), spike2_lcd_mini, SPIKE2_LCD_WIDTH, SPIKE2_LCD_HEIGHT)
ROM_START(swars_131)
  ROM_REGION(0x00e8b000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(b59e7f76) SHA1(0d61fc59fdc49ecaa34ae008939e651ad52c3a5d))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(17a6cbff) SHA1(ca24d7062a504766b98cd9f0a44e839a505a87fd))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(d58d2d08) SHA1(d7005fb65f8ac7c99f8caa3b79a8a6d6b8dd8000))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(bd83253d) SHA1(257bed4608640fd574013bb993556c406da7a07b))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(d0c20d63) SHA1(8c699ab2cec9eda2294adeb5cb0e47b635160ed8))
    ROM_LOAD("game", 0x00071000, 0x0065a35c, CRC(1d647a6b) SHA1(6bd633649aa202101a5ea2e1c476585638cae440))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x006cc000, 0x00009e0c, CRC(06bbd2e8) SHA1(147c1b7d2785debb8f466d80440c724d605769df))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x006d6000, 0x000092c8, CRC(c1f3a17c) SHA1(44e3219444841493c09b850afcfa58d3fe854168))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x006e0000, 0x0000bfe5, CRC(6521a900) SHA1(3d4befefb1f8acaede3d88848ed27afe1346abd0))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x006ec000, 0x00008784, CRC(56b89630) SHA1(e68e86501794aa15422abb15e6e0aa3a90c3eeae))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x006f5000, 0x00009e0c, CRC(aca0174f) SHA1(a99cf4ece9fcc61507ef0425d4f3fdc5cd061d6a))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x006ff000, 0x00008784, CRC(08f7a8a6) SHA1(047a0351aa8141c3755fc4b258ebc9501558e8d5))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x00708000, 0x00008784, CRC(d94958c7) SHA1(72257647f1c6d7a64ce701e8612e7c4404191ca0))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00711000, 0x00008784, CRC(e2bf142f) SHA1(59fd3f815184c563d74d02a9323faa2f760190fa))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0071a000, 0x00011a12, CRC(bd76a9af) SHA1(92ab8add35724f8da09f0b1824a4e7e6e7a89d33))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x0072c000, 0x000092c8, CRC(7b2999df) SHA1(c6361fcd54a57f5b7b3246cd2ccb7fec54d5fbda))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x00736000, 0x0000a950, CRC(a2f3e930) SHA1(a19062a248122f2b5b6d620bda05064ac4030552))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00741000, 0x00009e0c, CRC(32cdf183) SHA1(5df818be31289f29a55316013077fdfeb74e297d))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x0074b000, 0x0000cb29, CRC(1bfb93f1) SHA1(29f7dd11481805574a3fee52e7cfb2c3afe8cfa0))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00758000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00779000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x008a5000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00a0c000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00a0f000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00a2c000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00a97000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00aad000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00ab4000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00ad1000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00ae4000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00ae8000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00afb000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00b47000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00bc0000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00c1e000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00d11000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00d39000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00d6a000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d82000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d87000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00dbf000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e85000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e86000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e8a000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(swars_131, "Star Wars (Pro 1.31.0)", 2017, "Stern", spike2_mini, 0)

/*-------------------------------------------------------------------
/ Star Wars (Stern, 2019) - Home Edition
/ A model of its own: its own program, conagent, image.bin and node firmware (folder star_wars_elg;
/ it calls itself Star Wars Home), the root files the LE 1.31.0's, the kernel James Bond 60th's.
/ One node board runs it all, node 8 (Core, 520-7017-00): no cabinet board, so no coin switches,
/ meters or shaker, no slam tilt and no Action Button. START 56 (its lamp 7), the tilt pendulum 58,
/ the flipper buttons 8 and 10 (EOS 9, 11); the CPU board's 101 on (interlock 124). Its own numbers
/ throughout: 9 coils (trough 1, auto plunger 2, flippers 3, 4, both slings 5, the left and right
/ pops 7, the bottom pop 8, drop target reset 9, control gates 10), 72 switches, 86 LED channels,
/ Light References 1-98. The R2-D2 topper (node 12, optional) is fitted: lamps 194-196, his head on a
/ motor (its lines 191-193) that the library moves (mech 0) between the Away, Mid and Home optos (58-60
/ on Topper: 178-180 here, 58 is the tilt), a projector's motor on 197-199. Its one screen is an
/ 800x480 LCD, as James Bond
/ 60th's (machine driver spike2_800); no playfield mini LCD. Named by the owner: e for the Home
/ Edition. 3.1 GB in 1190 files, 44 of them ROMs: swars_110e/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT_LCD(swars_110e, "star_wars_elg", 199, FLIP_L, SPIKE2_SWITCHES(8, 10, 9, 11, 0, 0, 0, 0, 0, 0, 0, 0, 58, 0), SPIKE2_BOARD(12), spike2_lcd800, 800, 480)
ROM_START(swars_110e)
  ROM_REGION(0x00da3000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(c4c5ec14) SHA1(609852c1f72214dcf1c7b2c779461a90a91b96db))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(deb1526f) SHA1(8e804828ee6277131699cd8e1209065216c0db58))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(afc5c2c0) SHA1(68ac61d797b60a3d03f44d286f516984e7cb9e34))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(aedd1b95) SHA1(8658b6f899603c9ac0d6733d5d935b50d8adcd03))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(1243239b) SHA1(2887928b3990dd5b84444a9aad263a8e9b0f08f5))
    ROM_LOAD("game", 0x00071000, 0x00572250, CRC(b160af18) SHA1(ee9ca85b9e074b02ab9d6a54af226c8073c43bf9))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x005e4000, 0x00009e0c, CRC(2a836a9e) SHA1(d9b5b721454648418a9f43675e1c32af66311cf6))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x005ee000, 0x000092c8, CRC(b5ac558a) SHA1(353a245b406713e7c6fbaefbc181e6126d1e5ee4))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x005f8000, 0x0000bfe5, CRC(b23d8392) SHA1(3c60d4d65d0148fe2488c5d5c9740a892ee5d7ad))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00604000, 0x00008784, CRC(69efa0d5) SHA1(dcab94df0699727004614b0e44439c2de573e4a3))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x0060d000, 0x00009e0c, CRC(6d7aee07) SHA1(12971b7b53f5d95e4f3ac298f9c1faadd091cba4))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00617000, 0x00008784, CRC(a8739048) SHA1(23d0db8bfd89f0b33d9b46dd8323e865d80a1b2f))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x00620000, 0x00008784, CRC(6465cd0c) SHA1(b0d4fe250334274308406a8d7ccd7f494ab9d11d))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00629000, 0x00008784, CRC(5fea9313) SHA1(11615ed4413e2a14c3c83c169192adf3da31c0be))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x00632000, 0x00011a12, CRC(1853ce69) SHA1(83c4dd92f6c0db668de281a42e8686dc2f7db169))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x00644000, 0x000092c8, CRC(cc97cfe9) SHA1(7ec9e622c06fbcddbf2d06567798bc1744cdb02a))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0064e000, 0x0000a950, CRC(498423c6) SHA1(4258b541624e81f2e8100af3c08e5451ccac56e5))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00659000, 0x00009e0c, CRC(aee17f98) SHA1(e9ddcae7361579ba08662d9073b98e90d4bdd8de))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x00663000, 0x0000cb29, CRC(0d1b78f4) SHA1(075e99880c48ac76e6cdd6b9d8c33f66688a7072))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00670000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00691000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x007bd000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00924000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00927000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00944000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x009af000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x009c5000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x009cc000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x009e9000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x009fc000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00a00000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00a13000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00a5f000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00ad8000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00b36000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00c29000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00c51000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00c82000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00c9a000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00c9f000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00cd7000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00d9d000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00d9e000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00da2000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(swars_110e, "Star Wars (Home Edition 1.10.0)", 2019, "Stern", spike2_800, 0)

/*-------------------------------------------------------------------
/ The Beatles (Stern, 2018) - Diamond / Platinum / Gold
/ Deadpool's SDK, system 2.7.0, its cabinet numbered as Aerosmith's (coins 76-79, start 73, tilt 81,
/ slam 84; the CPU board's 101 on, interlock 124); no Action Button. Upper left and right flippers
/ (buttons 13, 14; EOS 23, 24; coils 8, 9). The record's motor runs from two LED channels on the
/ Playfield 1 board (Motor A0 / A1, 8-LP-4 / 8-LP-5): PinMAME's mechs 1 and 2, their Motor
/ Reference numbers. The topper (node 12, optional) is fitted: lamps 170-183, and 186-196 the letters
/ of BEATLEMANIA. 1.6 GB in 577 files, 44 of them ROMs: beatles_129h/ or a zip
/-------------------------------------------------------------------*/
SPIKE2_INIT(beatles, "beatles", 196, FLIP_L | FLIP_UL | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 14, 23, 24, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(12))
ROM_START(beatles_129h)
  ROM_REGION(0x00da0000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(c436a1b8) SHA1(fb353f253fbc5d7fd323ac5a029edd8c7f38dcb7))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(a36a659c) SHA1(84802d0d4624730c3ce96549fb20322ea11522cc))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(a98509ae) SHA1(653b665294079dafa68f8f7b5c9245df4aa898a6))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(48be6ee8) SHA1(d168df5126986cb4b5c3e7b2b99adb83e0c75966))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(a9c88b12) SHA1(dc8745560756ab078611ee10a79aaf6224db1168))
    ROM_LOAD("game", 0x00071000, 0x0056f3bc, CRC(d58d8666) SHA1(89bdc7b3f2ed1eaf6b8b6213ab1b199fbb56b91d))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x005e1000, 0x00009e0c, CRC(6cec5902) SHA1(9cc5838091649ebe2cff73485548a0ad3a50b634))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x005eb000, 0x000092c8, CRC(c781636e) SHA1(d3d7baa46fa2886249e0fa97b9a31b905edf9c7d))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x005f5000, 0x0000bfe5, CRC(f1ed0620) SHA1(bcd555f5357e8ac1a33b675021fdfc9da54a2166))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00601000, 0x00008784, CRC(23f1918d) SHA1(b24963b35335b4bf6e7870d37fa2a8a4d438a84c))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x0060a000, 0x00009e0c, CRC(e13d39fd) SHA1(94972a078fe9107ed4e3ab9b3d53d74e0c38cde0))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00614000, 0x00008784, CRC(aa815d25) SHA1(b1bb984eda4ac52602847479bc2c9f60126728cc))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0061d000, 0x00008784, CRC(0d6a124e) SHA1(f5c6b8a9fd67cf27e993a1cd9208f98a702301dc))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00626000, 0x00008784, CRC(7b9b6678) SHA1(607e2dd2f31b48a8551125b927ab742e714f9a13))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0062f000, 0x00011a12, CRC(c4f60c1d) SHA1(7f96236e06ae41a7a9d3ba5ee06c649837379c6c))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x00641000, 0x000092c8, CRC(73857d68) SHA1(9f22744976e3835cae3549f6df88a8759833f8e6))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0064b000, 0x0000a950, CRC(c6311c79) SHA1(0855e0c0d856f6ea41dcdd54407b173b9d7c0895))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00656000, 0x00009e0c, CRC(e8a53191) SHA1(5acd3260a977896236ed07b1eb5db763e7afb249))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x00660000, 0x0000cb29, CRC(e3a33541) SHA1(f551c0400a7640dfd2246dc48a77bc80d0df7359))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0066d000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0068e000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x007ba000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00921000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00924000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00941000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x009ac000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x009c2000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x009c9000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x009e6000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x009f9000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x009fd000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00a10000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00a5c000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00ad5000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00b33000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00c26000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00c4e000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00c7f000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00c97000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00c9c000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00cd4000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00d9a000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00d9b000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00d9f000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(beatles, 129h, "The Beatles (1.29.0)", 2018, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ The Beatles 1.28.0 (system 4.28): 1.29's switches, coils and LEDs with the manual's numbers (the
/ game's device tables, the same to the last name and place), boards, record motor, root files and
/ kernel; the same 577 files under the same names, and node firmware 1.33 in files of the same
/ sizes (other bytes). 21 differ: the program (1.29 is 1.28 with the super jackpot in Medley Mania
/ fixed), conagent, image.bin, the release notes and the 17 node firmware files. 1.6 GB in 577
/ files, 44 of them ROMs: beatles_128h/ or a zip
/-------------------------------------------------------------------*/
ROM_START(beatles_128h)
  ROM_REGION(0x00d9b000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(71f7ab0d) SHA1(51ba30b3ca921159bbb93807bced442ea824d0cd))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(2256fff3) SHA1(aee542faaafd032a67b86b0b470f7e5f3aa5d1a8))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(89d5bd1b) SHA1(89c84425db2b31c55fe6b26f6029a40bf31aeb83))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(555d2813) SHA1(fb5589dbe010954d9d52b83abc2d5d70300e9135))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(09a1b916) SHA1(070e8a9e920ac66ef41e727380b3008015b57fe8))
    ROM_LOAD("game", 0x00071000, 0x0056a6c4, CRC(7a67560c) SHA1(6304de060ea9109f97227ee96ff6a8101a10cd00))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x005dc000, 0x00009e0c, CRC(9c95fb91) SHA1(7ef0bd6a580adbb123369ba319e3ab10eb82f9ed))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x005e6000, 0x000092c8, CRC(7dd14b32) SHA1(cb633330f897aa79bbf5ea5d22dce2878851406b))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x005f0000, 0x0000bfe5, CRC(082357d7) SHA1(090545fcce8b06784eea9ff9ff047906e657401c))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x005fc000, 0x00008784, CRC(cc8bc503) SHA1(e6d4c7dd709be7a4b7f6284403baeb26bad01cdc))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x00605000, 0x00009e0c, CRC(5f4c791a) SHA1(e8d7abed0b77d6a8c5ce0752013a9e8902d42c13))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x0060f000, 0x00008784, CRC(73b142cf) SHA1(586b1b18a6c745ec023b3e8f4f7d8191acb1b4a5))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x00618000, 0x00008784, CRC(30033832) SHA1(0dc1940af0fb67fc239832acbe202de5aaa3fc52))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00621000, 0x00008784, CRC(a43de12e) SHA1(b64341112441652ade2328776e65515536387bc4))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0062a000, 0x00011a12, CRC(998746c4) SHA1(62a7b809924240c9078ccdca6927ab26de2bb0d0))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x0063c000, 0x000092c8, CRC(34961c18) SHA1(03c751e40a34cbb72890bc3bde37d58d811cefe0))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x00646000, 0x0000a950, CRC(994cc931) SHA1(741fd2da1991be3a8625ea2da1c0e38acf8a0d41))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00651000, 0x00009e0c, CRC(b050a614) SHA1(bd96248c2bcc0d6e148332a5e6b3abccb0bb6cb4))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x0065b000, 0x0000cb29, CRC(efdb9785) SHA1(ded9a3539e6a0e2fafcf58bd79bd45d753215a6a))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00668000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00689000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x007b5000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x0091c000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x0091f000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x0093c000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x009a7000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x009bd000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x009c4000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x009e1000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x009f4000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x009f8000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00a0b000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00a57000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00ad0000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00b2e000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00c21000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00c49000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00c7a000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00c92000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00c97000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00ccf000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00d95000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00d96000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00d9a000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(beatles, 128h, 129h, "The Beatles (1.28.0)", 2018, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Rush (Stern, 2022) - Limited Edition
/ Deadpool's SDK, system 2.7.0; the cabinet numbered as Aerosmith's (coins 76-79, start 73, tilt
/ 81, slam 84, Action Button 70 on the lockdown bar) but the CPU board's as Dungeons & Dragons'
/ (1001 on, interlock 1024). An upper right flipper on the right button's second leaf (14, EOS 24;
/ coil 9). The Drum Clock and the Time Machine's lift ramp are steppers on node 10 (Motor Reference
/ 1 and 3), which the program does not call optional: PinMAME's mechs 0 and 1, in steps from home
/ (Drum Clock Home 62, Lift Ramp Home 61). The cabinet lights are lamps 200-487 (node 2) and
/ the backbox speaker lights 600-668 (node 7), both optional boards fitted here, as is the
/ topper (node 12): lamps 500-529 and a drum of four awards on a coil (36, PinMAME's 54), which the
/ library turns (mech 2) past its switches 220-223; 224 is the Topper Frenzy's. 10.4 GB in 708
/ files, 44 of them ROMs: rush_119h/ or a
/ zip
/-------------------------------------------------------------------*/
SPIKE2_INIT(rush, "rush_le", 668, FLIP_L | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 14, 0, 24, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(2) | SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(rush_119h)
  ROM_REGION(0x0be66000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(ed96305f) SHA1(0f03f5083b7417dd824b5e4d1d98a68669d11c77))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(c27404eb) SHA1(00f476f6c0f965386fb81160483318acbc2e8244))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(4972c125) SHA1(4daffe652e61e943a6d56de3de542f506f14b5f9))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(52828ea5) SHA1(72d677bfc8e904889ec7cc9f309f5b57e40706e3))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(6a7c58a5) SHA1(c43dae8d0e7380817ba74fb269ecdd92e1235078))
    ROM_LOAD("game", 0x00071000, 0x0b63569c, CRC(7ea6d12f) SHA1(314bcd0ad8b0555b6c5f8950addf60d4200f2ac7))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x0b6a7000, 0x00009e0c, CRC(eef4ceb7) SHA1(59627c8d625648e2739bc80feab840d3a040453a))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x0b6b1000, 0x000092c8, CRC(89326f07) SHA1(44403936c2563e6e898a96e77f25bca469a1890e))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x0b6bb000, 0x0000bfe5, CRC(006d46d5) SHA1(a54383d8e97f8fe53a76a11bbff8ecce5e168800))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x0b6c7000, 0x00008784, CRC(9f965f59) SHA1(8ba921afbe3b902d2b85f92cb74ddda671cf8356))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x0b6d0000, 0x00009e0c, CRC(b571c86a) SHA1(9a1640184c2b8005c2d44344d06f1a3222fe89d3))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x0b6da000, 0x00008784, CRC(1e4c7de0) SHA1(3db997d367ec2decb5674666f5ebbc4da8083b89))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0b6e3000, 0x00008784, CRC(8ecbbbeb) SHA1(f21abc0dd677d68c9b4e01836067d76f19bfd0b1))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x0b6ec000, 0x00008784, CRC(c89ff7be) SHA1(f99e0de9afccc8b9cf4e40e141903f3731ab876f))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0b6f5000, 0x00011a12, CRC(caf53797) SHA1(1b70f951ea3088043f0a091bcf3b984b82ae1da6))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x0b707000, 0x000092c8, CRC(9ffa195f) SHA1(2a8e07b2f36615ad69cbf8db03aaa7fb915ead23))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0b711000, 0x0000a950, CRC(127e1eec) SHA1(6c31f2ef0790036465ac7bc985e234d03ca960dd))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x0b71c000, 0x00009e0c, CRC(a74b2041) SHA1(ec09f28fd210e889b44bfccd15ee1aa4c960ecfe))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x0b726000, 0x0000cb29, CRC(2aef0e40) SHA1(fc812de8f732238451aaa9ffc2980c769cc0bac3))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0b733000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0b754000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x0b880000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x0b9e7000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x0b9ea000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x0ba07000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x0ba72000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x0ba88000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x0ba8f000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x0baac000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x0babf000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x0bac3000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x0bad6000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x0bb22000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x0bb9b000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x0bbf9000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x0bcec000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x0bd14000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x0bd45000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x0bd5d000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x0bd62000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x0bd9a000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x0be60000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x0be61000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x0be65000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(rush, 119h, "Rush (Limited Edition 1.19.0)", 2022, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Rush (Stern, 2022) - Pro
/ Its own program and conagent (folder rush_pro; it calls itself RUSH PRO and has the alert
/ "PRE/LE CODE PRESENT ON PRO GAME"), image.bin and LCD scenes; the other 42 ROMs (node firmware
/ 1.33), the root files and the kernel are the LE 1.19.0's.
/ The LE's cabinet numbers (coins 76-79, start 73, tilt 81, slam 84, Action Button 70) and upper
/ right flipper (14, EOS 24; coil 9), without the stepper board (node 10: no Drum Clock and its
/ CLOCK 1-12 lamps, 129-140; no Time Machine lift ramp and its lamps, 144-149; so no mechs), the
/ VUK (coil 22; 55 is the Top Target), the side scoop's eject and trough lock (20, 18; no Lower
/ Side Scoop, 41), the up post (12; 32 is the Instrument Target) and the blue GI strings (153,
/ 156); 56 is the Center Ramp Opto, with a Center Ramp Flash (175). With nothing of its own past
/ 100, the CPU board's inputs are 101-124 (interlock 124), not the LE's 1001-1024. 19 coils, 97
/ switches, 510 LED channels, the LE's cabinet and speaker lights and topper (its drum mech 0 here),
/ boards 1, 4, 8, 9 (and 2, 7 and 12).
/ The set is named as upstream's are: a Limited Edition with h (rush_119h), the Pro without. 10.4 GB
/ in 708 files, 44 of them ROMs: rush_119/ or a zip
/-------------------------------------------------------------------*/
SPIKE2_INIT(rush_119, "rush_pro", 668, FLIP_L | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 14, 0, 24, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(2) | SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(rush_119)
  ROM_REGION(0x0be5b000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(ed96305f) SHA1(0f03f5083b7417dd824b5e4d1d98a68669d11c77))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(c27404eb) SHA1(00f476f6c0f965386fb81160483318acbc2e8244))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(4972c125) SHA1(4daffe652e61e943a6d56de3de542f506f14b5f9))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(52828ea5) SHA1(72d677bfc8e904889ec7cc9f309f5b57e40706e3))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(c327f34c) SHA1(ad81292b717fd48d9f7730cb57e0ad6811e9918f))
    ROM_LOAD("game", 0x00071000, 0x0b62a56c, CRC(76b7b636) SHA1(3a1743bf28989b2d8f8616c93149223607b98b41))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x0b69c000, 0x00009e0c, CRC(eef4ceb7) SHA1(59627c8d625648e2739bc80feab840d3a040453a))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x0b6a6000, 0x000092c8, CRC(89326f07) SHA1(44403936c2563e6e898a96e77f25bca469a1890e))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x0b6b0000, 0x0000bfe5, CRC(006d46d5) SHA1(a54383d8e97f8fe53a76a11bbff8ecce5e168800))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x0b6bc000, 0x00008784, CRC(9f965f59) SHA1(8ba921afbe3b902d2b85f92cb74ddda671cf8356))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x0b6c5000, 0x00009e0c, CRC(b571c86a) SHA1(9a1640184c2b8005c2d44344d06f1a3222fe89d3))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x0b6cf000, 0x00008784, CRC(1e4c7de0) SHA1(3db997d367ec2decb5674666f5ebbc4da8083b89))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0b6d8000, 0x00008784, CRC(8ecbbbeb) SHA1(f21abc0dd677d68c9b4e01836067d76f19bfd0b1))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x0b6e1000, 0x00008784, CRC(c89ff7be) SHA1(f99e0de9afccc8b9cf4e40e141903f3731ab876f))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0b6ea000, 0x00011a12, CRC(caf53797) SHA1(1b70f951ea3088043f0a091bcf3b984b82ae1da6))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x0b6fc000, 0x000092c8, CRC(9ffa195f) SHA1(2a8e07b2f36615ad69cbf8db03aaa7fb915ead23))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0b706000, 0x0000a950, CRC(127e1eec) SHA1(6c31f2ef0790036465ac7bc985e234d03ca960dd))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x0b711000, 0x00009e0c, CRC(a74b2041) SHA1(ec09f28fd210e889b44bfccd15ee1aa4c960ecfe))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x0b71b000, 0x0000cb29, CRC(2aef0e40) SHA1(fc812de8f732238451aaa9ffc2980c769cc0bac3))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0b728000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0b749000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x0b875000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x0b9dc000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x0b9df000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x0b9fc000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x0ba67000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x0ba7d000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x0ba84000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x0baa1000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x0bab4000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x0bab8000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x0bacb000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x0bb17000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x0bb90000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x0bbee000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x0bce1000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x0bd09000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x0bd3a000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x0bd52000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x0bd57000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x0bd8f000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x0be55000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x0be56000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x0be5a000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(rush_119, "Rush (Pro 1.19.0)", 2022, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ The Munsters (Stern, 2019) - Limited Edition
/ Deadpool's SDK, system 2.7.0; the cabinet and the CPU board's switches numbered as Dungeons &
/ Dragons' (coins 96-100, 102, start 93, tilt 101, slam 104, Action Button 90; 1001 on, interlock
/ 1024). The Pro's playfield and a lower playfield: its flippers (coils 8, 9) on the flipper
/ buttons' second leaves (13, 14, no EOS), its own trough (coil 28; 84 jam, 85-86) and VUK (27; 81),
/ orbits 79-80, ramp 82, machine target 83, two seven-segment digits (lamps 129-143), its GI (157)
/ and flashers (175-177). Herman's 2-bank targets (43-44) and his motor's up and down switches
/ (46-47); the RIGHT SPINNER the program lists has no manual number. The QR scanner (node 4) is
/ an optional board; the Raven topper (node 12) too, but fitted, as on the Pro. Six balls. 23 coils, 103
/ switches, 142 LED channels, lamps to 177, the topper's to 214. It calls itself MUNSTERS PRE/LE:
/ the Premium runs it
/ too. 2.5 GB in 767 files, 44 of them ROMs: munsters_128h/ or a zip
/-------------------------------------------------------------------*/
SPIKE2_INIT(munsters, "munsters_le", 214, FLIP_L | FLIP_UL | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 14, 0, 0, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(12))
ROM_START(munsters_128h)
  ROM_REGION(0x00dbb000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(cf117f1e) SHA1(e549c2f05f56fd24ca4869e62309a03d6874ea31))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(d5eb7528) SHA1(54644487a9b213c5dfc93b8b86dff68ad183d5a3))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(9d673357) SHA1(d711353b1601c6ed54662f560bd0c6ae50c802ff))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(c277c6d3) SHA1(e135b1a11364df0332fb60e4e5881a88511407d2))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(61494d71) SHA1(95ab0dbe9eae6c2039a86ddd0c6765fd3223e413))
    ROM_LOAD("game", 0x00071000, 0x0058a4d0, CRC(9515f1b1) SHA1(aad880bbb91d1d4989dd17c5fd795cfe0170ed59))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x005fc000, 0x00009e0c, CRC(b5d2f473) SHA1(4abe6b66bccb4aeef4e5f47680561f30bf8efd4a))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00606000, 0x000092c8, CRC(84ffad6c) SHA1(2b663c11fa8532618ccfa7a9ffcb72b6852c9f43))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00610000, 0x0000bfe5, CRC(9601ce9d) SHA1(bd8c496cbe0b452c91a28d3e7e5828ce1cad4fc7))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x0061c000, 0x00008784, CRC(100cc09c) SHA1(0b1505e59e72ab24c8b684914ff8f0905b0a4e56))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x00625000, 0x00009e0c, CRC(939ef45a) SHA1(05db9f9d0dee249771cbf418b55476344acd8ac8))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x0062f000, 0x00008784, CRC(8d4d6a5d) SHA1(06f7c50e60aa904a78f62436777ca26ea57e4d6b))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x00638000, 0x00008784, CRC(843bf43e) SHA1(87dabe68caa8213e67d1039cd6a0b33868cdb5cf))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00641000, 0x00008784, CRC(5abfe144) SHA1(a12f59b75998f470ff9a842efb85f74415e03d19))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0064a000, 0x00011a12, CRC(fb27656d) SHA1(1279696fcb59b14181a09aa0b1c2432ce13c0200))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x0065c000, 0x000092c8, CRC(4dacaa9d) SHA1(278e0e18c2cd00b6620dc24216ca8ab8b4fa2c49))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x00666000, 0x0000a950, CRC(b9ab2411) SHA1(9000fb7a7a9a6f75a4ee81b4bb048274d1e7e307))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00671000, 0x00009e0c, CRC(af4a12c3) SHA1(7b2e58c13df92c45097e2144829633a2391c3653))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x0067b000, 0x0000cb29, CRC(f189082c) SHA1(c60c9cd12adbba1c43c4670519230330b4c142a6))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00688000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x006a9000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x007d5000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x0093c000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x0093f000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x0095c000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x009c7000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x009dd000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x009e4000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00a01000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00a14000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00a18000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00a2b000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00a77000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00af0000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00b4e000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00c41000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00c69000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00c9a000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00cb2000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00cb7000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00cef000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00db5000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00db6000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00dba000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(munsters, 128h, "The Munsters (Limited Edition 1.28.0)", 2019, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ The Munsters (Stern, 2019) - Pro
/ Its own program and conagent; the other 42 ROMs are the LE's. The LE's cabinet numbers, without
/ the lower playfield, Herman's 2-bank targets and motor switches: no upper flipper and no mechs;
/ the Herman magnet (16), the up post (13) and the Spot trap door (15) are coils. A QR scanner
/ board (node 4). The Raven topper (node 12, optional) is fitted: lamps 200-214, the
/ raven on coil 30, and a clock whose hands the library turns (mech 0) with its switches Topper Home
/ and Hour (226, 227); its motor line has lamp number 1, which stays the Coin Enable's. 19 coils,
/ 88 switches, 114 LED channels, lamps to 171. The set is
/ named as upstream's are: a Limited Edition with h (munsters_128h), the Pro without. 2.5 GB in 767
/ files, 44 of them ROMs: munsters_128/ or a zip
/-------------------------------------------------------------------*/
SPIKE2_INIT(munsters_128, "munsters_pro", 214, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(12))
ROM_START(munsters_128)
  ROM_REGION(0x00dba000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(cf117f1e) SHA1(e549c2f05f56fd24ca4869e62309a03d6874ea31))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(d5eb7528) SHA1(54644487a9b213c5dfc93b8b86dff68ad183d5a3))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(9d673357) SHA1(d711353b1601c6ed54662f560bd0c6ae50c802ff))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(c277c6d3) SHA1(e135b1a11364df0332fb60e4e5881a88511407d2))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(0a89bd71) SHA1(b9b22bb98da16877f2c7bb5265b13d4570b0d3b1))
    ROM_LOAD("game", 0x00071000, 0x005893d0, CRC(6a277327) SHA1(e3dcec2f319f7d2067daff1119937b2cd84fc4b4))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x005fb000, 0x00009e0c, CRC(b5d2f473) SHA1(4abe6b66bccb4aeef4e5f47680561f30bf8efd4a))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00605000, 0x000092c8, CRC(84ffad6c) SHA1(2b663c11fa8532618ccfa7a9ffcb72b6852c9f43))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x0060f000, 0x0000bfe5, CRC(9601ce9d) SHA1(bd8c496cbe0b452c91a28d3e7e5828ce1cad4fc7))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x0061b000, 0x00008784, CRC(100cc09c) SHA1(0b1505e59e72ab24c8b684914ff8f0905b0a4e56))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x00624000, 0x00009e0c, CRC(939ef45a) SHA1(05db9f9d0dee249771cbf418b55476344acd8ac8))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x0062e000, 0x00008784, CRC(8d4d6a5d) SHA1(06f7c50e60aa904a78f62436777ca26ea57e4d6b))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x00637000, 0x00008784, CRC(843bf43e) SHA1(87dabe68caa8213e67d1039cd6a0b33868cdb5cf))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00640000, 0x00008784, CRC(5abfe144) SHA1(a12f59b75998f470ff9a842efb85f74415e03d19))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x00649000, 0x00011a12, CRC(fb27656d) SHA1(1279696fcb59b14181a09aa0b1c2432ce13c0200))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x0065b000, 0x000092c8, CRC(4dacaa9d) SHA1(278e0e18c2cd00b6620dc24216ca8ab8b4fa2c49))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x00665000, 0x0000a950, CRC(b9ab2411) SHA1(9000fb7a7a9a6f75a4ee81b4bb048274d1e7e307))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00670000, 0x00009e0c, CRC(af4a12c3) SHA1(7b2e58c13df92c45097e2144829633a2391c3653))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x0067a000, 0x0000cb29, CRC(f189082c) SHA1(c60c9cd12adbba1c43c4670519230330b4c142a6))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00687000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x006a8000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x007d4000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x0093b000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x0093e000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x0095b000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x009c6000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x009dc000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x009e3000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00a00000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00a13000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00a17000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00a2a000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00a76000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00aef000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00b4d000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00c40000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00c68000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00c99000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00cb1000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00cb6000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00cee000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00db4000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00db5000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00db9000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(munsters_128, "The Munsters (Pro 1.28.0)", 2019, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Iron Maiden: Legacy of the Beast (Stern, 2018) - Limited Edition
/ The second Spike 2 title. Its cabinet numbered as Aerosmith's (coins 76-79, start 73, tilt 81,
/ slam 84, the Action Button 70 on the lockdown bar; the CPU board's 101 on, interlock 124). Upper
/ left and right flippers on the buttons' second leaves (13, 14; EOS 23, 24; coils 8, 9). Two
/ motors run on the upper playfield's pinnode (node 9) itself, as motor channels: the Sarcophagus
/ lock's ramp, between Ramp Motor CPU Unload and Load (switches 62, 63; Unload 64 and Flat 65 on
/ the way), and the diverter, Down and Up (67, 66) - PinMAME's mechs 0 and 1, each its drive. The
/ playfield's twelve Intelligent Domes (180-215) are the WS2812 Lamps Only board's (node 10). The
/ program knows two toppers, both optional: the Spitfire's lights (node 12, 220-233), fitted, and the
/ other's (node 13, 240-253), not: the game picks by the board that answers. 2.2 GB in 485 files, 44 of them ROMs: iron_118h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(iron, "iron_maiden_le", 233, FLIP_L | FLIP_UL | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 14, 23, 24, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(12))
ROM_START(iron_118h)
  ROM_REGION(0x00e3f000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(ae4522e3) SHA1(de3948d569365c5e6d16aaf332043c8ea385b3a2))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(726ace86) SHA1(13c02ac238964bee268b2bcce7b912c094057d2a))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(55bdbe30) SHA1(45d81bfb28d56f21339128df0b0ab3680f4d48b2))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(3344d91c) SHA1(83f73e6461baa260eaf0efa2b12bb22aae8e66ed))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(86d5729a) SHA1(f003d308f3fe6c718508d0f8253bdebbe73b2969))
    ROM_LOAD("game", 0x00071000, 0x0060e358, CRC(96be1990) SHA1(bb4d0690998cf1523fd385f288b57385041d87b7))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00680000, 0x00009e0c, CRC(e4ffedbe) SHA1(2f22a0a84ca4b05add50c114f1b95b460fa6ef79))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x0068a000, 0x000092c8, CRC(5816beda) SHA1(8b41938ba2fe1c246bbb23e7bf1238e810a8f704))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00694000, 0x0000bfe5, CRC(25d7f95c) SHA1(39e9f8c2df1316a4f67af85846d18cc60cbf7038))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x006a0000, 0x00008784, CRC(a7c35c45) SHA1(307fc72efd0f3e8e5a534d4fb5398ee00cde5566))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x006a9000, 0x00009e0c, CRC(271fb7c2) SHA1(debe94f4e71ce50b170caff9153aee2044fbf95a))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x006b3000, 0x00008784, CRC(a20f20cd) SHA1(b811c10f6768850611c5ff03f209c105008af7d6))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x006bc000, 0x00008784, CRC(1591bae1) SHA1(d07fb25878919327387dc12c348e90d2157d27cb))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x006c5000, 0x00008784, CRC(5d8c62dd) SHA1(522281f050abd6a51e3a6ad29716d770a0c4a42c))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x006ce000, 0x00011a12, CRC(5a556456) SHA1(ad9d1ead84ba6ed4cbcfe3a466690b1f1a489130))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x006e0000, 0x000092c8, CRC(03152de5) SHA1(d4a3c948c4d9ceb2207ad2229ea39e6b440aba2e))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x006ea000, 0x0000a950, CRC(66a15c27) SHA1(018acb716bed6e7210da574d63cf291d81891d0e))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x006f5000, 0x00009e0c, CRC(607f758f) SHA1(47e33bf31fc6875d785db6bc7787209e22f712ab))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x006ff000, 0x0000cb29, CRC(faee7b78) SHA1(dfe2d7e7086b4859ad55632f1961c716fd01f7bf))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0070c000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0072d000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00859000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x009c0000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x009c3000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x009e0000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00a4b000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00a61000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00a68000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00a85000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00a98000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00a9c000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00aaf000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00afb000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00b74000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00bd2000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00cc5000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00ced000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00d1e000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d36000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d3b000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00d73000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e39000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e3a000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e3e000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(iron, 118h, "Iron Maiden: Legacy of the Beast (Limited Edition 1.18.0)", 2018, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Iron Maiden 1.17.0: 1.18's switches, coils, boards (1, 8, 9, 10), motor channels (the lock ramp and
/ the diverter: PinMAME's mechs 0 and 1), root files and kernel, and node firmware files of the same
/ names and version (1.33) but other contents; its own program, conagent, image.bin and 5 LCD scenes.
/ Its device tables list the six motor control lines (node 9, 56-61) as drivers without a number
/ (1.18: LEDs 1-3, 5-7); the game runs the motors through the motor channels, never those lines as
/ coils (harness: nothing past the coin meter, 51, in a game). 2.2 GB in 485 files, 44 of them
/ ROMs: iron_117h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
ROM_START(iron_117h)
  ROM_REGION(0x00e40000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(a3ebf40b) SHA1(596b9a6b77c5093ed1719bd5c82eb6837c1c8b33))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(9e86716f) SHA1(9788883bba4f54c239f4dfa455d0946371caa6c4))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(7c10c900) SHA1(017108aeb26c2aa22cecd23e8dda5069ed4ee74c))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(fb33f3f1) SHA1(817ac8c097ab82790ba4600a898f19c8967c7e61))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(2fca310a) SHA1(eda571d6eaa28dc078a3234e2b421858a99d43a3))
    ROM_LOAD("game", 0x00071000, 0x0060f268, CRC(2631ee47) SHA1(723e17305ef1ce43d4ab5aca134c0b87a740b5cb))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00681000, 0x00009e0c, CRC(f1688011) SHA1(63d0d3977a76ae03fa5db5996355dab690bddb5e))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x0068b000, 0x000092c8, CRC(602ddea1) SHA1(0ec0fb9220f8d5494ab7b521ee0bd863e5030d13))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00695000, 0x0000bfe5, CRC(1a29f11f) SHA1(46a7e5ec371a03e5eef79a8773ca95ecd9b2440a))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x006a1000, 0x00008784, CRC(c7ea62c4) SHA1(84ffe7ea62162aee168786fe55fb3ac8e11d55f8))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x006aa000, 0x00009e0c, CRC(aba78d39) SHA1(8f64433baf8021235993af67dc3a90fb61cea07c))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x006b4000, 0x00008784, CRC(641ef7f7) SHA1(3f81df0469d95d896607c8eccbae96a18b9c3eb7))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x006bd000, 0x00008784, CRC(66d5caa1) SHA1(bf6ea6dccdeb57aad16ceeffca2c21804038bc74))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x006c6000, 0x00008784, CRC(ba08c6b9) SHA1(4f9cdbb1e956f16c1d22c02381144d761143169e))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x006cf000, 0x00011a12, CRC(1a3a6c1f) SHA1(f5e6686e18cbcf47582cb2536d3470f732bfdadc))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x006e1000, 0x000092c8, CRC(461bd527) SHA1(613ff58fe39dadb8b907cba566d3d3db0b8df497))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x006eb000, 0x0000a950, CRC(a2014188) SHA1(ce26de6768a6c61f15e650bda25a1948f4cf3905))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x006f6000, 0x00009e0c, CRC(d253aa06) SHA1(11f9c0f822cc93960a7f7fd834371310b1606ae5))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x00700000, 0x0000cb29, CRC(6673131b) SHA1(6f7ee522a6e1c4cd5cce99027be04207ee7c9b22))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0070d000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0072e000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x0085a000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x009c1000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x009c4000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x009e1000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00a4c000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00a62000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00a69000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00a86000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00a99000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00a9d000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00ab0000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00afc000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00b75000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00bd3000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00cc6000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00cee000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00d1f000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d37000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d3c000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00d74000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e3a000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e3b000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e3f000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(iron, 117h, 118h, "Iron Maiden: Legacy of the Beast (Limited Edition 1.17.0)", 2018, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Beastie Boys, an unofficial MOD of Iron Maiden: Legacy of the Beast LE 1.16.0 (a modified card,
/ BEASTIES2 iron_maiden_le-1_16_0.Release.8G.sdcard.raw). Stern's 1.16.0 (system 2.7.0, the program
/ built Nov 7 2024; Stern's install index on the card, spk/index/iron_maiden_le-1_16_0.sidx, names
/ its 418 files) with 237 LCD files changed (217 in three scenes, of other sizes: the index's 2.1 GB
/ become 3.8 GB; 20 more of the same size) and the program and image.bin changed in place (the
/ index's sizes, other MD5s; the program's display text names the MOD's modes). 1.18's switches,
/ coils and LEDs on the same boards and channels (the game's device tables; the older SDK's names in
/ capitals, the Action Button its LOCKDOWN BUTTON), boards (1, 8, 9, 10), motor channels (the lock
/ ramp and the diverter: PinMAME's mechs 0 and 1), root files and kernel; node firmware 1.19 (15
/ files, so 42 ROMs; 1.18: 1.33, 17). Its program has no table of the manual's coil numbers (all 0),
/ so its 22 coils take 1.18's by name (spike2_coilNumbers; all named alike, on the same outputs): a
/ table made for 1.18 runs it. A retheme has a name of its own, as upstream's MODs do: several may
/ share one base version. The topper (12) is fitted as 1.18's. A clone of iron_118h.
/ 3.8 GB in 418 files, 42 of them ROMs: beastie_116h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(beastie_116h, "iron_maiden_le", 233, FLIP_L | FLIP_UL | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 14, 23, 24, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(12))
ROM_START(beastie_116h)
  ROM_REGION(0x00d78000, REGION_USER1, 0)
    ROM_LOAD("coil4node-LPC1112_101-1_19_0.hex", 0x00000000, 0x00008784, CRC(a5a06d17) SHA1(11c7922de0668584493b8228839c50ab3f322129))
    ROM_LOAD("coil4node-LPC1112_201-1_19_0.hex", 0x00009000, 0x00008784, CRC(b2e723c6) SHA1(2f281c607dd97fb7978841a01111a933f474c552))
    ROM_LOAD("coil4node-LPC1313-1_19_0.hex", 0x00012000, 0x0000f839, CRC(4dd91f8c) SHA1(ce4f7679128a991a71379ed1d41c53f63c407afd))
    ROM_LOAD("conagent", 0x00022000, 0x0003ccac, CRC(9c00ff1e) SHA1(6d959228e0980aa30187ac17a7a513e0114a15fb))
    ROM_LOAD("game", 0x0005f000, 0x00567b00, CRC(f68e858f) SHA1(2b3df50047b965e42af4d708c43e8db52e3470c0))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_19_0.hex", 0x005c7000, 0x00009e0c, CRC(58ff2acb) SHA1(af327d81bbd04fc33f0edcd35a6d21cd118c1449))
    ROM_LOAD("hdminode-LPC1313-1_19_0.hex", 0x005d1000, 0x0000b494, CRC(c952289f) SHA1(d338f70854f4dae5360a99ae6cd3600ae46ece14))
    ROM_LOAD("lcdnode-LPC1113_302-1_19_0.hex", 0x005dd000, 0x0000bfe5, CRC(0ebf18a9) SHA1(8dd3b70f691b4da87ecc2f64f923be20eb49e086))
    ROM_LOAD("magsensornode-LPC812-1_19_0.hex", 0x005e9000, 0x00008784, CRC(0da36615) SHA1(7372786e7be5283d5dc7ac70f319ef181f9186de))
    ROM_LOAD("node4-LPC1124_303-1_19_0.hex", 0x005f2000, 0x00009e0c, CRC(53f56022) SHA1(a1b87e03128409989b1d682b41acc0e81c45c478))
    ROM_LOAD("node4-LPC812-1_19_0.hex", 0x005fc000, 0x00008784, CRC(02990403) SHA1(317a5fc4022fbdf8633fa386fe6d94ca8d939fa1))
    ROM_LOAD("pinnode-LPC1112_101-1_19_0.hex", 0x00605000, 0x00008784, CRC(0b1b98ca) SHA1(ec7143e304b3c2d504d9b776bfc1b3718dabcc3a))
    ROM_LOAD("pinnode-LPC1112_201-1_19_0.hex", 0x0060e000, 0x00008784, CRC(d9a44970) SHA1(d28933025fc3dc8e9a5739f365f3535ecc2ac5d6))
    ROM_LOAD("pinnode-LPC1313-1_19_0.hex", 0x00617000, 0x0001037d, CRC(70dab867) SHA1(e8d75e7ff1f63d0ae21999576a2ca7c1c1538c8a))
    ROM_LOAD("tmc2590node-LPC1313-1_19_0.hex", 0x00628000, 0x00008784, CRC(88b1a848) SHA1(f02382c2966c71365a418d5dab5fafad79081f77))
    ROM_LOAD("tmc5041node-LPC1313-1_19_0.hex", 0x00631000, 0x00009e0c, CRC(66fa9468) SHA1(f20d9d860315254d696ada204d4e6410a65fdb78))
    ROM_LOAD("ws2812node-LPC1313-1_19_0.hex", 0x0063b000, 0x00009e0c, CRC(de805c5e) SHA1(26442e2f2a2bb384c9a9efbd64eceb3f5c968350))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00645000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00666000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00792000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x008f9000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x008fc000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00919000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00984000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x0099a000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x009a1000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x009be000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x009d1000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x009d5000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x009e8000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00a34000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00aad000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00b0b000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00bfe000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00c26000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00c57000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00c6f000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00c74000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00cac000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00d72000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00d73000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00d77000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEFNV(beastie_116h, iron_118h, "Beastie Boys (Iron Maiden: Legacy of the Beast Limited Edition 1.16.0 unofficial MOD)", 2026, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Iron Maiden: Legacy of the Beast (Stern, 2018) - Pro
/ Its own program and conagent (folder iron_maiden_pro; it calls itself IRON MAIDEN PRO and has the
/ alert "PRE/LE CODE PRESENT ON PRO GAME"), image.bin and 20 LCD scenes; the other 42 ROMs (node
/ firmware 1.33), the root files and the kernel are the LE 1.18.0's. The LE's cabinet numbers (coins
/ 76-79, start 73, tilt 81, slam 84, Action Button 70; interlock 124) and upper left and right
/ flippers (13, 14; EOS 23, 24; coils 8, 9), without the WS2812 board (node 10: no Intelligent
/ Domes, 180-215), the Sarcophagus lock ramp and the diverter (no motor lines 1-3, 5-7, so no mechs;
/ no Up/Down Ramp 15 or its release 20, no switches 62-67), the Tomb Lock Gate (16), the Top Eject
/ (18, 48) and the lock's switches (40-42); no Clairvoyant Orb RGB (32-34) or spots (165, 166, 171),
/ a Clairvoyant Orb Flash (174) instead; 28 and 39 are plain targets. 18 coils, 91 switches, 141 LED
/ channels, lamps to 174 and the topper's (12) 220-233, as the LE's; boards 1, 8, 9. The set is named
/ as upstream's are: a Limited Edition with h (iron_118h), the Pro without. 2.2 GB in 485 files, 44 of them ROMs: iron_118/ or a zip, with
/ boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(iron_118, "iron_maiden_pro", 233, FLIP_L | FLIP_UL | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 14, 23, 24, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(12))
ROM_START(iron_118)
  ROM_REGION(0x00e28000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(ae4522e3) SHA1(de3948d569365c5e6d16aaf332043c8ea385b3a2))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(726ace86) SHA1(13c02ac238964bee268b2bcce7b912c094057d2a))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(55bdbe30) SHA1(45d81bfb28d56f21339128df0b0ab3680f4d48b2))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(3344d91c) SHA1(83f73e6461baa260eaf0efa2b12bb22aae8e66ed))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(061c588e) SHA1(cf6a5db351b66527374d8eb40700017b916374fb))
    ROM_LOAD("game", 0x00071000, 0x005f7860, CRC(b2ac6baf) SHA1(0e8d911476e0b8a3a8f7ab72f2b52e51daaeb2a1))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00669000, 0x00009e0c, CRC(e4ffedbe) SHA1(2f22a0a84ca4b05add50c114f1b95b460fa6ef79))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00673000, 0x000092c8, CRC(5816beda) SHA1(8b41938ba2fe1c246bbb23e7bf1238e810a8f704))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x0067d000, 0x0000bfe5, CRC(25d7f95c) SHA1(39e9f8c2df1316a4f67af85846d18cc60cbf7038))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00689000, 0x00008784, CRC(a7c35c45) SHA1(307fc72efd0f3e8e5a534d4fb5398ee00cde5566))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x00692000, 0x00009e0c, CRC(271fb7c2) SHA1(debe94f4e71ce50b170caff9153aee2044fbf95a))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x0069c000, 0x00008784, CRC(a20f20cd) SHA1(b811c10f6768850611c5ff03f209c105008af7d6))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x006a5000, 0x00008784, CRC(1591bae1) SHA1(d07fb25878919327387dc12c348e90d2157d27cb))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x006ae000, 0x00008784, CRC(5d8c62dd) SHA1(522281f050abd6a51e3a6ad29716d770a0c4a42c))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x006b7000, 0x00011a12, CRC(5a556456) SHA1(ad9d1ead84ba6ed4cbcfe3a466690b1f1a489130))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x006c9000, 0x000092c8, CRC(03152de5) SHA1(d4a3c948c4d9ceb2207ad2229ea39e6b440aba2e))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x006d3000, 0x0000a950, CRC(66a15c27) SHA1(018acb716bed6e7210da574d63cf291d81891d0e))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x006de000, 0x00009e0c, CRC(607f758f) SHA1(47e33bf31fc6875d785db6bc7787209e22f712ab))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x006e8000, 0x0000cb29, CRC(faee7b78) SHA1(dfe2d7e7086b4859ad55632f1961c716fd01f7bf))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x006f5000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00716000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00842000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x009a9000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x009ac000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x009c9000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00a34000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00a4a000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00a51000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00a6e000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00a81000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00a85000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00a98000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00ae4000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00b5d000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00bbb000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00cae000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00cd6000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00d07000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d1f000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d24000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00d5c000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e22000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e23000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e27000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(iron_118, "Iron Maiden: Legacy of the Beast (Pro 1.18.0)", 2018, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Beastie Boys, an unofficial MOD of Iron Maiden: Legacy of the Beast Pro 1.16.0 (a modified card,
/ BEASTIES2 iron_maiden_pro-1_16_0.Release_FULLUPGRAGE.raw). Stern's Pro 1.16.0 (system 2.7.0, the
/ program built Nov 7 2024; the card's index, spk/index/iron_maiden_pro-1_16_0.sidx, names its 418
/ files) with 227 LCD files changed (211 in three scenes, of other sizes; 16 more of the same size)
/ and the program and image.bin changed in place (the index's sizes, other MD5s; the program's display
/ text names the MOD's modes). Pro 1.18's switches, coils and LEDs on the same boards and channels
/ (names in capitals, LOCKDOWN BUTTON), boards (1, 8, 9), root files and kernel; node firmware 1.19,
/ as the LE MOD's. No table of the manual's coil numbers: its 18 coils take Pro 1.18's by name.
/ The topper (12) is fitted as 1.18's. A clone of iron_118.
/ 2.2 GB in 418 files, 42 of them ROMs: beastie_116/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(beastie_116, "iron_maiden_pro", 233, FLIP_L | FLIP_UL | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 14, 23, 24, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(12))
ROM_START(beastie_116)
  ROM_REGION(0x00d60000, REGION_USER1, 0)
    ROM_LOAD("coil4node-LPC1112_101-1_19_0.hex", 0x00000000, 0x00008784, CRC(a5a06d17) SHA1(11c7922de0668584493b8228839c50ab3f322129))
    ROM_LOAD("coil4node-LPC1112_201-1_19_0.hex", 0x00009000, 0x00008784, CRC(b2e723c6) SHA1(2f281c607dd97fb7978841a01111a933f474c552))
    ROM_LOAD("coil4node-LPC1313-1_19_0.hex", 0x00012000, 0x0000f839, CRC(4dd91f8c) SHA1(ce4f7679128a991a71379ed1d41c53f63c407afd))
    ROM_LOAD("conagent", 0x00022000, 0x0003ccac, CRC(792f512a) SHA1(21e7c5540c78e509aef4ce65cc719a59d2ee831b))
    ROM_LOAD("game", 0x0005f000, 0x0054fdd8, CRC(684ea005) SHA1(d16cd62c058170426fc68a918a6013aaac741627))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_19_0.hex", 0x005af000, 0x00009e0c, CRC(58ff2acb) SHA1(af327d81bbd04fc33f0edcd35a6d21cd118c1449))
    ROM_LOAD("hdminode-LPC1313-1_19_0.hex", 0x005b9000, 0x0000b494, CRC(c952289f) SHA1(d338f70854f4dae5360a99ae6cd3600ae46ece14))
    ROM_LOAD("lcdnode-LPC1113_302-1_19_0.hex", 0x005c5000, 0x0000bfe5, CRC(0ebf18a9) SHA1(8dd3b70f691b4da87ecc2f64f923be20eb49e086))
    ROM_LOAD("magsensornode-LPC812-1_19_0.hex", 0x005d1000, 0x00008784, CRC(0da36615) SHA1(7372786e7be5283d5dc7ac70f319ef181f9186de))
    ROM_LOAD("node4-LPC1124_303-1_19_0.hex", 0x005da000, 0x00009e0c, CRC(53f56022) SHA1(a1b87e03128409989b1d682b41acc0e81c45c478))
    ROM_LOAD("node4-LPC812-1_19_0.hex", 0x005e4000, 0x00008784, CRC(02990403) SHA1(317a5fc4022fbdf8633fa386fe6d94ca8d939fa1))
    ROM_LOAD("pinnode-LPC1112_101-1_19_0.hex", 0x005ed000, 0x00008784, CRC(0b1b98ca) SHA1(ec7143e304b3c2d504d9b776bfc1b3718dabcc3a))
    ROM_LOAD("pinnode-LPC1112_201-1_19_0.hex", 0x005f6000, 0x00008784, CRC(d9a44970) SHA1(d28933025fc3dc8e9a5739f365f3535ecc2ac5d6))
    ROM_LOAD("pinnode-LPC1313-1_19_0.hex", 0x005ff000, 0x0001037d, CRC(70dab867) SHA1(e8d75e7ff1f63d0ae21999576a2ca7c1c1538c8a))
    ROM_LOAD("tmc2590node-LPC1313-1_19_0.hex", 0x00610000, 0x00008784, CRC(88b1a848) SHA1(f02382c2966c71365a418d5dab5fafad79081f77))
    ROM_LOAD("tmc5041node-LPC1313-1_19_0.hex", 0x00619000, 0x00009e0c, CRC(66fa9468) SHA1(f20d9d860315254d696ada204d4e6410a65fdb78))
    ROM_LOAD("ws2812node-LPC1313-1_19_0.hex", 0x00623000, 0x00009e0c, CRC(de805c5e) SHA1(26442e2f2a2bb384c9a9efbd64eceb3f5c968350))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0062d000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0064e000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x0077a000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x008e1000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x008e4000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00901000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x0096c000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00982000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00989000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x009a6000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x009b9000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x009bd000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x009d0000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00a1c000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00a95000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00af3000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00be6000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00c0e000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00c3f000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00c57000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00c5c000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00c94000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00d5a000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00d5b000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00d5f000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEFNV(beastie_116, iron_118, "Beastie Boys (Iron Maiden: Legacy of the Beast Pro 1.16.0 unofficial MOD)", 2026, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Guardians of the Galaxy (Stern, 2017) - Limited Edition
/ Its own cabinet numbers: coins 90-93 (Fifth, Sixth 94, 96), start 84, tournament 85, the Lockdown
/ Button 80, tilt 95, slam 98; the CPU board's 101 on, interlock 124. Two flippers. The Orb and
/ Groot's jaw are motors the game drives line by line, as LED channels of the playfield's pinnode
/ (node 9) to its Serial Motor Driver board - no motor commands on the bus. Their lines are mechs 1-3
/ (Orb: Enable, Control 1, Control 2) and 5-7 (jaw), levels: with Enable on, Control 1 alone runs a
/ motor Away, Control 2 alone Home (Orb 51 / 52, Groot 47 / 46, the table's to close; the game homes
/ both at boot). The Kickback (24) is a board rule on the Kickback Opto (36). Groot's Trough 42-45
/ holds locked balls and starts empty. Lamps 300-347 are the topper's (node 12, optional, fitted).
/ 5.2 GB in 632 files, 44 of them ROMs: gotg_115h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(gotg, "guardians_le", 347, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 90, 91, 92, 93, 95, 98), SPIKE2_BOARD(12))
ROM_START(gotg_115h)
  ROM_REGION(0x00e0e000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(bcb8bca8) SHA1(cd7dbdd0aa27a379247b85596e22c5cfae5d21cc))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(fc5f3667) SHA1(ab914efa2376167daf0897a067d9fa51274ef5d1))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(596cce86) SHA1(4d8ca7ee34d9ef3b5b8deabf32203fce0c4e2f51))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(21205c17) SHA1(3202394ff37fdd47539a5b31281ac3b75dd2af19))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(1534f2b3) SHA1(c4e71ca98e5e366dea806e18ce55e5bceacca4ac))
    ROM_LOAD("game", 0x00071000, 0x005dd750, CRC(46f768eb) SHA1(51d5b323c5a33db4317dd7936ad4cbb42a4b8dc9))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x0064f000, 0x00009e0c, CRC(73304d1e) SHA1(81e785ff97533c0f02358828e3fba2e1a177870f))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00659000, 0x000092c8, CRC(368831c4) SHA1(2deb9ae8c6c018ad97fa53cead25c19e0e2215b9))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00663000, 0x0000bfe5, CRC(26cd47ed) SHA1(dab36b654bee229e222063751be5321ca7fc2597))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x0066f000, 0x00008784, CRC(59347fb9) SHA1(d6f9fa49632760c23e314478922a842ded80b810))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x00678000, 0x00009e0c, CRC(c589e1a2) SHA1(1ae2d140f5a28dd3bf73f33bf508f15374b3e85b))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00682000, 0x00008784, CRC(ef6b36bb) SHA1(62cb92a9951b2eca1c26f40a491e77c181888fea))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0068b000, 0x00008784, CRC(d5a0f9e2) SHA1(9148624bc5a873c0a97e58dec83a23c58674fbd6))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00694000, 0x00008784, CRC(a849e9ce) SHA1(fb53e38d0f974d6acdb69873c8772f3c93702699))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0069d000, 0x00011a12, CRC(fd4ecde2) SHA1(8179384554371090d77e5e594de78964bb0f6b01))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x006af000, 0x000092c8, CRC(e507b801) SHA1(4f1dcef0d3fadc0e1456e32a0e86a500813f4cd1))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x006b9000, 0x0000a950, CRC(dc45aa26) SHA1(4704da6c18e78453ed1ce5520a4c7cb5cb718413))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x006c4000, 0x00009e0c, CRC(1c1c8cb9) SHA1(2a9ad9347ed12eb136282333719bea01adf78444))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x006ce000, 0x0000cb29, CRC(dc7ff588) SHA1(6824c12f321b8e99e3dca10b762417be05522634))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x006db000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x006fc000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00828000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x0098f000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00992000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x009af000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00a1a000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00a30000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00a37000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00a54000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00a67000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00a6b000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00a7e000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00aca000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00b43000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00ba1000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00c94000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00cbc000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00ced000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d05000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d0a000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00d42000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e08000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e09000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e0d000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(gotg, 115h, "Guardians of the Galaxy (Limited Edition 1.15.0)", 2017, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Guardians of the Galaxy (Stern, 2017) - Pro
/ Its own program and conagent (folder guardians; the Premium and the LE run guardians_le); the
/ other 42 ROMs, the root files and the kernel are the LE 1.15.0's. The LE's cabinet numbers
/ (coins 90-93, start 84, the Lockdown Button 80, tilt 95, slam 98, interlock 124), two flippers,
/ Groot's Trough (42-45, the lock) and the Kickback (24, Opto 36), on three boards (1, 8, 9): no
/ nodes 10 and 11, so single-colour inserts numbered anew (lamps to 169), no Left and Right Magnets
/ (19, 22; a Top Magnet, 21), no Rocket Raccoon (25), no spinners (34, 54). The Orb's and Groot's
/ jaw motors are the same lines, LEDs 1-3 and 5-7 (mechs 1-3, 5-7), on node 8 here; Groot's Home
/ and Away (47, 46) as the LE's, the Orb without Home and Away (the LE's 51, 52). 300-347 are the
/ topper's (node 12, optional, fitted). 95 switches, 21 coils, 168 LED channels. The set is named
/ as upstream's are: a Limited Edition with h (gotg_115h), the Pro without. 5.2 GB in 632 files, 44
/ of them ROMs: gotg_115/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(gotg_115, "guardians", 347, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 90, 91, 92, 93, 95, 98), SPIKE2_BOARD(12))
ROM_START(gotg_115)
  ROM_REGION(0x00e0c000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(bcb8bca8) SHA1(cd7dbdd0aa27a379247b85596e22c5cfae5d21cc))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(fc5f3667) SHA1(ab914efa2376167daf0897a067d9fa51274ef5d1))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(596cce86) SHA1(4d8ca7ee34d9ef3b5b8deabf32203fce0c4e2f51))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(21205c17) SHA1(3202394ff37fdd47539a5b31281ac3b75dd2af19))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(cae7f42c) SHA1(449f33fee7511757c27baff4a47f6167e3d4f297))
    ROM_LOAD("game", 0x00071000, 0x005db7c0, CRC(08a9c1aa) SHA1(1421ce718404e452d7cbdfa943144d703cc6fbba))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x0064d000, 0x00009e0c, CRC(73304d1e) SHA1(81e785ff97533c0f02358828e3fba2e1a177870f))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00657000, 0x000092c8, CRC(368831c4) SHA1(2deb9ae8c6c018ad97fa53cead25c19e0e2215b9))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00661000, 0x0000bfe5, CRC(26cd47ed) SHA1(dab36b654bee229e222063751be5321ca7fc2597))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x0066d000, 0x00008784, CRC(59347fb9) SHA1(d6f9fa49632760c23e314478922a842ded80b810))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x00676000, 0x00009e0c, CRC(c589e1a2) SHA1(1ae2d140f5a28dd3bf73f33bf508f15374b3e85b))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00680000, 0x00008784, CRC(ef6b36bb) SHA1(62cb92a9951b2eca1c26f40a491e77c181888fea))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x00689000, 0x00008784, CRC(d5a0f9e2) SHA1(9148624bc5a873c0a97e58dec83a23c58674fbd6))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00692000, 0x00008784, CRC(a849e9ce) SHA1(fb53e38d0f974d6acdb69873c8772f3c93702699))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0069b000, 0x00011a12, CRC(fd4ecde2) SHA1(8179384554371090d77e5e594de78964bb0f6b01))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x006ad000, 0x000092c8, CRC(e507b801) SHA1(4f1dcef0d3fadc0e1456e32a0e86a500813f4cd1))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x006b7000, 0x0000a950, CRC(dc45aa26) SHA1(4704da6c18e78453ed1ce5520a4c7cb5cb718413))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x006c2000, 0x00009e0c, CRC(1c1c8cb9) SHA1(2a9ad9347ed12eb136282333719bea01adf78444))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x006cc000, 0x0000cb29, CRC(dc7ff588) SHA1(6824c12f321b8e99e3dca10b762417be05522634))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x006d9000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x006fa000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00826000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x0098d000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00990000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x009ad000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00a18000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00a2e000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00a35000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00a52000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00a65000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00a69000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00a7c000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00ac8000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00b41000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00b9f000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00c92000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00cba000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00ceb000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d03000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d08000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00d40000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e06000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e07000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e0b000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(gotg_115, "Guardians of the Galaxy (Pro 1.15.0)", 2017, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Stranger Things (Stern, 2019) - Limited Edition
/ Numbered as The Munsters: coins 96-99 (Fifth, Sixth 100, 102), start 93, tournament 94, Action 90,
/ tilt 101, slam 104, the CPU board's 1001-1024. Two flippers. The screen ramp's lift motor is two
/ LED lines of the playfield's pinnode (node 9), Motor A Control 1A and 2A: mechs 1 and 2, levels
/ (the table moves the panel and closes Screen Motor Up 82 / Down 83). Lamps 180-395 are the
/ topper's (node 12, optional, fitted: 72 RGB lights). 5.5 GB in 8874 files, 44 of them ROMs: stle_113h/ or a zip, with
/ boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT_PROJECTOR(stle, "stranger_things_le", 395, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(12))
ROM_START(stle_113h)
  ROM_REGION(0x01034000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(75ef6cf3) SHA1(76ae097e5b38378672358a93addeef954392ab91))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(16ce889e) SHA1(a633f90dd936454296470ddf126f83e9fc1730c4))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(45f93637) SHA1(40e38df21a4ddc40bf6b9ffe9c42c7b250c412f0))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(d7fb7753) SHA1(5a9a46959a740576ae5d881743b9999db200ec24))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(1b569c72) SHA1(86d23e51fc24b1a6febde80e9c6fc4975a8a6ebf))
    ROM_LOAD("game", 0x00071000, 0x00803b04, CRC(46f40fd7) SHA1(18433f8a2f97fe35422657880579b5ff6357e005))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00875000, 0x00009e0c, CRC(a893ea19) SHA1(55925be92f942242fd0f5c746f0f8d6bbf294a38))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x0087f000, 0x000092c8, CRC(cbf8e055) SHA1(97216139951df6de065e312086b07fa06046d1f0))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00889000, 0x0000bfe5, CRC(d8cd7602) SHA1(a50a88e2a81248df66358c12be9fcdb18d96db28))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00895000, 0x00008784, CRC(15ff52e8) SHA1(ba2fa7822f9cd6c7e13a43b98e37cec554074b2f))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x0089e000, 0x00009e0c, CRC(1efff977) SHA1(8ee302452405bb5de287c004a34cbb4b7fe65034))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x008a8000, 0x00008784, CRC(0418301c) SHA1(7ffd9d20ddce475c141d4171a92a72d4dc0b8814))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x008b1000, 0x00008784, CRC(d2041f5c) SHA1(436c314bf3dadc0ea8997a7eafead1e46c5ca899))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x008ba000, 0x00008784, CRC(a6174281) SHA1(e2b1502ef8c55e5eca624246cc1bb589f667fe69))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x008c3000, 0x00011a12, CRC(ed3997ff) SHA1(3fad3365b3f52b58775f03253f076caa6085e525))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x008d5000, 0x000092c8, CRC(2cb7a14d) SHA1(80e2ab08dccc79a69d0a20ec502ed58495f36b9f))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x008df000, 0x0000a950, CRC(a01d9b51) SHA1(e4fb012247b5b8299fdd75bcf190814ce37962dc))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x008ea000, 0x00009e0c, CRC(8f0870fe) SHA1(ee48ff743bc06fd6de2d1d748472e80aa7c91982))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x008f4000, 0x0000cb29, CRC(13fbde7d) SHA1(03e42b4e320366f7abf56a9b549131bb379653df))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00901000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00922000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00a4e000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00bb5000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00bb8000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00bd5000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00c40000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00c56000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00c5d000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00c7a000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00c8d000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00c91000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00ca4000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00cf0000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00d69000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00dc7000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00eba000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00ee2000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00f13000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00f2b000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00f30000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00f68000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x0102e000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x0102f000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x01033000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(stle, 113h, "Stranger Things (Limited Edition 1.13.0)", 2019, "Stern", spike2_projector, 0)

/*-------------------------------------------------------------------
/ Stranger Things 1.12.0 (STRANGER THINGS LE V1.12.0): 1.13's switches and LEDs (the game's device
/ tables, harness; their names in capitals), boards (1, 8, 9), root files and kernel; its own
/ program, conagent, image.bin and 118 LCD scenes, node firmware 1.19 (15 files, so 42 ROMs; 1.13:
/ 1.33, 17 files) and none of 1.13's online-service screens (37 files). Its program has no table
/ of the manual's coil numbers (1.13 has one), and its device table's own are not 1.13's (flippers
/ L/R 5/6, slings 3/4, shaker 8, pops 9/10, ...; the meters and the ticket dispenser 0), so its 20
/ coils take 1.13's by name (spike2_coilNumbers; all 20 named alike, on the same outputs): a table
/ made for 1.13 runs it. A game (harness): coins on the coin meter (51, as 1.13's), START, then
/ START again for the mode of play (1.12 asks), GAME ON (33), the trough (1), flippers 3/4, slings
/ 5/6. 5.3 GB in 8835 files, 42 of them ROMs: stle_112h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
ROM_START(stle_112h)
  ROM_REGION(0x00f6c000, REGION_USER1, 0)
    ROM_LOAD("coil4node-LPC1112_101-1_19_0.hex", 0x00000000, 0x00008784, CRC(537d4bf4) SHA1(b0a018bbfdb0ed7004089d3ed2d7c97fe885b81f))
    ROM_LOAD("coil4node-LPC1112_201-1_19_0.hex", 0x00009000, 0x00008784, CRC(751bcfea) SHA1(72a9e116612cbeb13992efbc2f2751005c54dad8))
    ROM_LOAD("coil4node-LPC1313-1_19_0.hex", 0x00012000, 0x0000f839, CRC(4434f90f) SHA1(1a11c38ac7a0d26f867d4d53d0cdb091501e4287))
    ROM_LOAD("conagent", 0x00022000, 0x0003ccac, CRC(693ddaf3) SHA1(43c84b0ee5395dbc369b2cb4e29530717c634627))
    ROM_LOAD("game", 0x0005f000, 0x0075b7cc, CRC(f889664d) SHA1(6078cfa32b554b0ab1b3380202353c6d87b1ffc1))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_19_0.hex", 0x007bb000, 0x00009e0c, CRC(3459b249) SHA1(a61116dc47b0336b34197d9c7cd8a205b81d9c92))
    ROM_LOAD("hdminode-LPC1313-1_19_0.hex", 0x007c5000, 0x0000b494, CRC(b403c054) SHA1(0b0bebbf2642bbbca36248252c1ad6a7c6c95c28))
    ROM_LOAD("lcdnode-LPC1113_302-1_19_0.hex", 0x007d1000, 0x0000bfe5, CRC(9e10fde1) SHA1(16eaef430e17676c5d5a17e3c78f92a4e413e845))
    ROM_LOAD("magsensornode-LPC812-1_19_0.hex", 0x007dd000, 0x00008784, CRC(317f95fe) SHA1(e86a3d5b1b719f91373b231d15da4c7d91da9666))
    ROM_LOAD("node4-LPC1124_303-1_19_0.hex", 0x007e6000, 0x00009e0c, CRC(4c5b6f10) SHA1(615887e91a232b538d8268b3cce4401f9b8d8b43))
    ROM_LOAD("node4-LPC812-1_19_0.hex", 0x007f0000, 0x00008784, CRC(7d3d919d) SHA1(b40a1fa1358933685a5f9c24e62d0718010672fa))
    ROM_LOAD("pinnode-LPC1112_101-1_19_0.hex", 0x007f9000, 0x00008784, CRC(e57576b0) SHA1(186e4f3157e54a66d9a5d4f09ec7ccf34f700e2c))
    ROM_LOAD("pinnode-LPC1112_201-1_19_0.hex", 0x00802000, 0x00008784, CRC(d5161c14) SHA1(f12665a55711ba1aa54cfda7686476911ee1162d))
    ROM_LOAD("pinnode-LPC1313-1_19_0.hex", 0x0080b000, 0x0001037d, CRC(27e1c458) SHA1(b5504b331c4509a75c6645aafd0e97c79bcaceed))
    ROM_LOAD("tmc2590node-LPC1313-1_19_0.hex", 0x0081c000, 0x00008784, CRC(5398a267) SHA1(c016124273e5b6822d8773bfd908c07759f46806))
    ROM_LOAD("tmc5041node-LPC1313-1_19_0.hex", 0x00825000, 0x00009e0c, CRC(045bc43f) SHA1(df928cc0d2b9faa8fd56745a97d32d54dfdc2afd))
    ROM_LOAD("ws2812node-LPC1313-1_19_0.hex", 0x0082f000, 0x00009e0c, CRC(01f58b9c) SHA1(c7edcf59fae6362c730ad85e00311a91f74bdb13))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00839000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0085a000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00986000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00aed000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00af0000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00b0d000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00b78000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00b8e000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00b95000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00bb2000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00bc5000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00bc9000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00bdc000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00c28000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00ca1000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00cff000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00df2000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00e1a000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00e4b000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00e63000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00e68000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00ea0000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00f66000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00f67000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00f6b000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(stle, 112h, 113h, "Stranger Things (Limited Edition 1.12.0)", 2019, "Stern", spike2_projector, 0)

/*-------------------------------------------------------------------
/ Stranger Things (Stern, 2019) - Pro
/ Its own program and conagent (folder stranger_things, the program the Premium's and LE's too, but
/ built as the Pro: the alert "PRE/LE CODE PRESENT ON PRO GAME"); the other 42 ROMs (node firmware
/ 1.33), the root files and the kernel are the LE 1.13.0's. The LE's cabinet numbers and boards (1,
/ 8, 9), the screen ramp and its lift motor (mechs 1, 2; Up 82, Down 83, opto 84) and lamps to 174,
/ but the screen's home is Down (the LE's Up): at boot it runs 2A until Down, at START 1A until Up (a
/ 4.2 s time-out without it), then the trough. Without the projector (the game never opens /dev/fb2:
/ one display), the Telekinesis Lock and its Backpanel Lock switches (16; 67, 68), the Left Ramp
/ Diverter (17) and the Demogorgon's kicker (25; the Demogorgon Opto, 72, stays). 17 coils, 97
/ switches, 338 LED channels, the topper's (12) lamps 180-395 as the LE's. The set is stp_113, the Limited Edition's stle_113h (the owner: STLE is
/ Stranger Things Limited Edition, which the Pro is not). 4.4 GB in 6437 files, 44 of them ROMs:
/ stp_113/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(stp, "stranger_things", 395, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(12))
ROM_START(stp_113)
  ROM_REGION(0x00fbe000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(75ef6cf3) SHA1(76ae097e5b38378672358a93addeef954392ab91))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(16ce889e) SHA1(a633f90dd936454296470ddf126f83e9fc1730c4))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(45f93637) SHA1(40e38df21a4ddc40bf6b9ffe9c42c7b250c412f0))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(d7fb7753) SHA1(5a9a46959a740576ae5d881743b9999db200ec24))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(ccecf9bc) SHA1(923dc2476a57e95ec2261257f522acaadcc28bb5))
    ROM_LOAD("game", 0x00071000, 0x0078d140, CRC(06a29d55) SHA1(70d77f2ea9bd257cc2c0f7d726c7621473ac73cb))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x007ff000, 0x00009e0c, CRC(a893ea19) SHA1(55925be92f942242fd0f5c746f0f8d6bbf294a38))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00809000, 0x000092c8, CRC(cbf8e055) SHA1(97216139951df6de065e312086b07fa06046d1f0))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00813000, 0x0000bfe5, CRC(d8cd7602) SHA1(a50a88e2a81248df66358c12be9fcdb18d96db28))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x0081f000, 0x00008784, CRC(15ff52e8) SHA1(ba2fa7822f9cd6c7e13a43b98e37cec554074b2f))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x00828000, 0x00009e0c, CRC(1efff977) SHA1(8ee302452405bb5de287c004a34cbb4b7fe65034))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00832000, 0x00008784, CRC(0418301c) SHA1(7ffd9d20ddce475c141d4171a92a72d4dc0b8814))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0083b000, 0x00008784, CRC(d2041f5c) SHA1(436c314bf3dadc0ea8997a7eafead1e46c5ca899))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00844000, 0x00008784, CRC(a6174281) SHA1(e2b1502ef8c55e5eca624246cc1bb589f667fe69))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0084d000, 0x00011a12, CRC(ed3997ff) SHA1(3fad3365b3f52b58775f03253f076caa6085e525))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x0085f000, 0x000092c8, CRC(2cb7a14d) SHA1(80e2ab08dccc79a69d0a20ec502ed58495f36b9f))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x00869000, 0x0000a950, CRC(a01d9b51) SHA1(e4fb012247b5b8299fdd75bcf190814ce37962dc))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00874000, 0x00009e0c, CRC(8f0870fe) SHA1(ee48ff743bc06fd6de2d1d748472e80aa7c91982))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x0087e000, 0x0000cb29, CRC(13fbde7d) SHA1(03e42b4e320366f7abf56a9b549131bb379653df))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0088b000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x008ac000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x009d8000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00b3f000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00b42000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00b5f000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00bca000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00be0000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00be7000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00c04000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00c17000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00c1b000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00c2e000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00c7a000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00cf3000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00d51000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00e44000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00e6c000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00e9d000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00eb5000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00eba000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00ef2000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00fb8000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00fb9000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00fbd000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(stp, 113, "Stranger Things (Pro 1.13.0)", 2019, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Foo Fighters (Stern, 2023) - Limited Edition
/ Its own cabinet numbers: coins 106 (left), 107 (right), 108 (center), 109 (fourth; Fifth 110,
/ Sixth 112), start 103, tournament 104, the Lockdown Button 100 (it launches the ball), tilt 111,
/ slam 114; the CPU board's 1001-1024, interlock 1024. Upper left and right flippers on the
/ buttons' second leaves (13, 14; EOS 23, 24; coils 8, 9): the left one on the LE's upper
/ playfield. Six balls. The Overlord's fork: FORK RELEASE (14) lets it up as a ball reaches the
/ OVERLORD OPTO (50) - a capture; OVERLORD FORK UP (52) closes - and FORK DOWN (13) lets the ball go;
/ the game puts it down at power-on and at a game's start. OVERLORD HIT (19) answers a hit on the
/ Overlord's target (51). Lamps to 237 (the shooter lane's lights, 235-237, are the cabinet
/ board's), the cabinet's expressive lighting 240-527 (node 2) and the backbox speaker lights 820-888
/ (node 7), both optional boards fitted here. The game numbers its speaker lights 220-288, over the
/ flashers, the shooter lane's lights and the cabinet's: here they are 600 higher, which nothing
/ else has. The topper is two optional boards, both fitted: node 13 lamps 530-715, node 12 lamps
/ 720-725, the head's servo (coil 40, PinMAME's 54) and two switches (241, 242) that only help the
/ game find the head's centre: open, it keeps its own. With it the game has the Toy Time topper mode.
/ 5.2 GB in 911 files, 44 of them ROMs (the program alone 62 MB): ff_104h/ or a zip, with
/ boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT_SPEAKERS(ff, "foo_fighters_le", 888, FLIP_L | FLIP_UL | FLIP_UR, 600, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 14, 23, 24, 106, 107, 108, 109, 111, 114), SPIKE2_BOARD(2) | SPIKE2_BOARD(7) | SPIKE2_BOARD(12) | SPIKE2_BOARD(13))
ROM_START(ff_104h)
  ROM_REGION(0x043c4000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(40ed1565) SHA1(4d2af424556891f5d2d4c6447d135f5900185fff))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(44dfe889) SHA1(97ce7453301edb4f171802660d26cc9c0f2d7324))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(5d4456d5) SHA1(878fc59b89991f23dc408720706eaabb3fe75ed9))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(3374d39b) SHA1(371bd72e5896b9b8b3413ade532862bf87401117))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(761fb8b0) SHA1(d602c60b7f8a19056b5f8a61b26233a5fdba87b2))
    ROM_LOAD("game", 0x00071000, 0x03b93a74, CRC(6ffb846d) SHA1(ffe498952469d35b997f7cedc38405b018d47117))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x03c05000, 0x00009e0c, CRC(5fe9510f) SHA1(b20cfc6f78484eb021ef556edc6448554082ce74))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x03c0f000, 0x000092c8, CRC(179f9d7d) SHA1(c96bff156d98d09bfea7eb0c871770d1b70c10d8))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x03c19000, 0x0000bfe5, CRC(cfe214fe) SHA1(7957363e16c8c26197db2cf58b33fafec1130a59))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x03c25000, 0x00008784, CRC(f467eb5f) SHA1(92cb2bc526e68d481514919fb82bde0046d0ae1c))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x03c2e000, 0x00009e0c, CRC(a22e1a94) SHA1(0b33f19224cb97c4dc8557a96032c27422133ae4))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x03c38000, 0x00008784, CRC(c96066bb) SHA1(ddb57a98eec71c3b5bc36633bfe76686ca9ede94))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x03c41000, 0x00008784, CRC(3a59728e) SHA1(cd48795567c9ea970559c230320dfac7f9cfff3c))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x03c4a000, 0x00008784, CRC(039e7554) SHA1(9f2ffb3487696dff7c7c02cc91207caa34fedb70))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x03c53000, 0x00011a12, CRC(8ee887f5) SHA1(2393ffb4c1276293aa60e21ecc0a7177492711d2))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x03c65000, 0x000092c8, CRC(52e3a940) SHA1(fae498a80105e0483788c9a2b17cface1b729587))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x03c6f000, 0x0000a950, CRC(919df044) SHA1(769c6554ea2d3f1c962634e89fcdc98898b8cc62))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x03c7a000, 0x00009e0c, CRC(625b9cd9) SHA1(faf5a00a331542ce23af124bf3e415e02e71fef5))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x03c84000, 0x0000cb29, CRC(68523946) SHA1(49a5d2766be6d52dae16de796075f98207d53768))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x03c91000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x03cb2000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x03dde000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x03f45000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x03f48000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x03f65000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x03fd0000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x03fe6000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x03fed000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x0400a000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x0401d000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x04021000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x04034000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x04080000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x040f9000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x04157000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x0424a000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x04272000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x042a3000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x042bb000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x042c0000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x042f8000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x043be000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x043bf000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x043c3000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(ff, 104h, "Foo Fighters (Limited Edition 1.04.0)", 2023, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Foo Fighters (Stern, 2023) - Pro
/ Its own program and conagent; the other 42 ROMs are the LE's. The LE's cabinet numbers and
/ Overlord fork (FORK RELEASE 14 up, FORK DOWN 13, OVERLORD FORK UP 52, opto 50, target 51),
/ without the upper playfield (its flipper: button 13, EOS 23, coil 8; the diverter 15; switches 60,
/ 70-75; lamps 180-204, 231, 233), the outlane up post (10), the Overlord's magnet (17) and hit
/ coil (19). The upper right flipper on the right button's second leaf (14; EOS 24; coil 9). Six
/ balls. Lamps to 237 (232 is the AREA 51 FLASH), 409 LED channels; the backbox speaker lights 820-888
/ as the LE's (node 7, 220-288 in the game), no cabinet lights; the LE's topper (nodes 12 and 13).
/ The set is named as upstream's are: a
/ Limited Edition with h (ff_104h), the Pro without. 5.2 GB in 911 files, 44 of them ROMs: ff_104/ or
/ a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT_SPEAKERS(ff_104, "foo_fighters_pro", 888, FLIP_L | FLIP_UR, 600, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 14, 0, 24, 106, 107, 108, 109, 111, 114), SPIKE2_BOARD(7) | SPIKE2_BOARD(12) | SPIKE2_BOARD(13))
ROM_START(ff_104)
  ROM_REGION(0x043b6000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(40ed1565) SHA1(4d2af424556891f5d2d4c6447d135f5900185fff))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(44dfe889) SHA1(97ce7453301edb4f171802660d26cc9c0f2d7324))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(5d4456d5) SHA1(878fc59b89991f23dc408720706eaabb3fe75ed9))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(3374d39b) SHA1(371bd72e5896b9b8b3413ade532862bf87401117))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(07f9fe72) SHA1(1d4b27cbc73a5a080ca8986739c1500421b10d96))
    ROM_LOAD("game", 0x00071000, 0x03b85b64, CRC(3d0239fc) SHA1(6b260f8585ed0db8a6ab9c6e462baf4c4defa2c5))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x03bf7000, 0x00009e0c, CRC(5fe9510f) SHA1(b20cfc6f78484eb021ef556edc6448554082ce74))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x03c01000, 0x000092c8, CRC(179f9d7d) SHA1(c96bff156d98d09bfea7eb0c871770d1b70c10d8))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x03c0b000, 0x0000bfe5, CRC(cfe214fe) SHA1(7957363e16c8c26197db2cf58b33fafec1130a59))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x03c17000, 0x00008784, CRC(f467eb5f) SHA1(92cb2bc526e68d481514919fb82bde0046d0ae1c))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x03c20000, 0x00009e0c, CRC(a22e1a94) SHA1(0b33f19224cb97c4dc8557a96032c27422133ae4))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x03c2a000, 0x00008784, CRC(c96066bb) SHA1(ddb57a98eec71c3b5bc36633bfe76686ca9ede94))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x03c33000, 0x00008784, CRC(3a59728e) SHA1(cd48795567c9ea970559c230320dfac7f9cfff3c))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x03c3c000, 0x00008784, CRC(039e7554) SHA1(9f2ffb3487696dff7c7c02cc91207caa34fedb70))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x03c45000, 0x00011a12, CRC(8ee887f5) SHA1(2393ffb4c1276293aa60e21ecc0a7177492711d2))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x03c57000, 0x000092c8, CRC(52e3a940) SHA1(fae498a80105e0483788c9a2b17cface1b729587))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x03c61000, 0x0000a950, CRC(919df044) SHA1(769c6554ea2d3f1c962634e89fcdc98898b8cc62))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x03c6c000, 0x00009e0c, CRC(625b9cd9) SHA1(faf5a00a331542ce23af124bf3e415e02e71fef5))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x03c76000, 0x0000cb29, CRC(68523946) SHA1(49a5d2766be6d52dae16de796075f98207d53768))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x03c83000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x03ca4000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x03dd0000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x03f37000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x03f3a000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x03f57000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x03fc2000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x03fd8000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x03fdf000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x03ffc000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x0400f000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x04013000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x04026000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x04072000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x040eb000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x04149000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x0423c000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x04264000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x04295000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x042ad000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x042b2000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x042ea000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x043b0000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x043b1000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x043b5000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END

CORE_GAMEDEFNV(ff_104, "Foo Fighters (Pro 1.04.0)", 2023, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Foo Fighters 1.05.0 - Limited Edition: 1.04's switches, coils and LEDs (the game's device
/ tables, harness), boards (1, 4, 8, 9), root files and kernel; its own program and conagent, and
/ the node firmware at 1.42 (1.04: 1.33). 4.9 GB in 911 files, 44 of them ROMs: ff_105h/ or a
/ zip, with boot/zImage
/-------------------------------------------------------------------*/
ROM_START(ff_105h)
  ROM_REGION(0x04425000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_42_0.hex", 0x00000000, 0x00010ec1, CRC(f52ddd2c) SHA1(59d43bbb89a4169470b11eb231a5edd8b9a50795))
    ROM_LOAD("coil4node-LPC1112_101-1_42_0.hex", 0x00011000, 0x00008784, CRC(111e8382) SHA1(660e86752c227ec9a2ab5822eb3b2b50722d0bd1))
    ROM_LOAD("coil4node-LPC1112_201-1_42_0.hex", 0x0001a000, 0x00008784, CRC(f92ae024) SHA1(1674f76048c81ca0ac97df0c4e22b7ed4e078567))
    ROM_LOAD("coil4node-LPC1313-1_42_0.hex", 0x00023000, 0x00010ec1, CRC(bcc8a2c7) SHA1(9554c4981fbb2b694d01d43470ac9f53266222cc))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(4fe63167) SHA1(870f7c0766c1665a67df1eb899dc64f5a5821199))
    ROM_LOAD("game", 0x00071000, 0x03bf4b04, CRC(6a5b510f) SHA1(8d5fc7e2abd8a0003c8fdc4ddbc2c0afc16e5aac))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_42_0.hex", 0x03c66000, 0x00009e0c, CRC(e3754cf1) SHA1(1d952d0418c5f958432f09d8119d039a464cdbff))
    ROM_LOAD("hdminode-LPC1313-1_42_0.hex", 0x03c70000, 0x000092c8, CRC(0c69fbe4) SHA1(6e3f304b7c55d45ac441350b68f7268507c67ad5))
    ROM_LOAD("lcdnode-LPC1113_302-1_42_0.hex", 0x03c7a000, 0x0000bfe5, CRC(d3a4a648) SHA1(da4d0b56f03f8ba7089b65dc24606e070b0ff359))
    ROM_LOAD("magsensornode-LPC812-1_42_0.hex", 0x03c86000, 0x00008784, CRC(3ad883c5) SHA1(07953f717e32951fc3b5bb25fbae582a583bcd60))
    ROM_LOAD("node4-LPC1124_303-1_42_0.hex", 0x03c8f000, 0x00009e0c, CRC(36056377) SHA1(635bb7b81f78a94da33ed09568a28e781b1757cb))
    ROM_LOAD("node4-LPC812-1_42_0.hex", 0x03c99000, 0x00008784, CRC(691b82f3) SHA1(5e1519197abbd61b9f0a9ae10718e567a5b88838))
    ROM_LOAD("pinnode-LPC1112_101-1_42_0.hex", 0x03ca2000, 0x00008784, CRC(28b78a64) SHA1(27b58b9a63d9ff2b8fc1b377ee88ea5016a9b932))
    ROM_LOAD("pinnode-LPC1112_201-1_42_0.hex", 0x03cab000, 0x00008784, CRC(d3917732) SHA1(9872fc5c371b2d35baf5e3b48d000046cf07b0ed))
    ROM_LOAD("pinnode-LPC1313-1_42_0.hex", 0x03cb4000, 0x00011a12, CRC(aa181f92) SHA1(9ba99b641653f7ed56d6020865774ba91e22ad1d))
    ROM_LOAD("tmc2590node-LPC1313-1_42_0.hex", 0x03cc6000, 0x000092c8, CRC(5bbdeda1) SHA1(dc2fd5f8a5248741f906f5171cc4e1467cc3011d))
    ROM_LOAD("tmc5041node-LPC1313-1_42_0.hex", 0x03cd0000, 0x0000a950, CRC(1a4db022) SHA1(b794d601685299028dc0450d36ac9707f6318b0a))
    ROM_LOAD("ws2812node-LPC1313-1_42_0.hex", 0x03cdb000, 0x00009e0c, CRC(af6404e5) SHA1(b991da0c481b30b3370672d7f7a3b56467c7b207))
    ROM_LOAD("ws2812pinnode-LPC1313-1_42_0.hex", 0x03ce5000, 0x0000cb29, CRC(7de6ddde) SHA1(d184ff8c339d546ce2d4ee95572016147d586dee))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x03cf2000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x03d13000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x03e3f000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x03fa6000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x03fa9000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x03fc6000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x04031000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x04047000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x0404e000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x0406b000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x0407e000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x04082000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x04095000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x040e1000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x0415a000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x041b8000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x042ab000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x042d3000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x04304000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x0431c000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x04321000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x04359000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x0441f000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x04420000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x04424000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(ff, 105h, 104h, "Foo Fighters (Limited Edition 1.05.0)", 2023, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Foo Fighters 1.05.0 - Pro: 1.04's switches, coils and LEDs, boards, root files and kernel; its
/ own program and conagent; the other 42 ROMs are the 1.05 LE's (node firmware 1.42). 4.9 GB in
/ 911 files, 44 of them ROMs: ff_105/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT_SPEAKERS(ff_105, "foo_fighters_pro", 888, FLIP_L | FLIP_UR, 600, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 14, 0, 24, 106, 107, 108, 109, 111, 114), SPIKE2_BOARD(7) | SPIKE2_BOARD(12) | SPIKE2_BOARD(13))
ROM_START(ff_105)
  ROM_REGION(0x04410000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_42_0.hex", 0x00000000, 0x00010ec1, CRC(f52ddd2c) SHA1(59d43bbb89a4169470b11eb231a5edd8b9a50795))
    ROM_LOAD("coil4node-LPC1112_101-1_42_0.hex", 0x00011000, 0x00008784, CRC(111e8382) SHA1(660e86752c227ec9a2ab5822eb3b2b50722d0bd1))
    ROM_LOAD("coil4node-LPC1112_201-1_42_0.hex", 0x0001a000, 0x00008784, CRC(f92ae024) SHA1(1674f76048c81ca0ac97df0c4e22b7ed4e078567))
    ROM_LOAD("coil4node-LPC1313-1_42_0.hex", 0x00023000, 0x00010ec1, CRC(bcc8a2c7) SHA1(9554c4981fbb2b694d01d43470ac9f53266222cc))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(079bcb7d) SHA1(7978b6b73dda7eae30481fd53e6406ddb87af007))
    ROM_LOAD("game", 0x00071000, 0x03bdf36c, CRC(1f56b0ca) SHA1(4ea712c11ad21192eb7e490ee8da114d5acb140d))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_42_0.hex", 0x03c51000, 0x00009e0c, CRC(e3754cf1) SHA1(1d952d0418c5f958432f09d8119d039a464cdbff))
    ROM_LOAD("hdminode-LPC1313-1_42_0.hex", 0x03c5b000, 0x000092c8, CRC(0c69fbe4) SHA1(6e3f304b7c55d45ac441350b68f7268507c67ad5))
    ROM_LOAD("lcdnode-LPC1113_302-1_42_0.hex", 0x03c65000, 0x0000bfe5, CRC(d3a4a648) SHA1(da4d0b56f03f8ba7089b65dc24606e070b0ff359))
    ROM_LOAD("magsensornode-LPC812-1_42_0.hex", 0x03c71000, 0x00008784, CRC(3ad883c5) SHA1(07953f717e32951fc3b5bb25fbae582a583bcd60))
    ROM_LOAD("node4-LPC1124_303-1_42_0.hex", 0x03c7a000, 0x00009e0c, CRC(36056377) SHA1(635bb7b81f78a94da33ed09568a28e781b1757cb))
    ROM_LOAD("node4-LPC812-1_42_0.hex", 0x03c84000, 0x00008784, CRC(691b82f3) SHA1(5e1519197abbd61b9f0a9ae10718e567a5b88838))
    ROM_LOAD("pinnode-LPC1112_101-1_42_0.hex", 0x03c8d000, 0x00008784, CRC(28b78a64) SHA1(27b58b9a63d9ff2b8fc1b377ee88ea5016a9b932))
    ROM_LOAD("pinnode-LPC1112_201-1_42_0.hex", 0x03c96000, 0x00008784, CRC(d3917732) SHA1(9872fc5c371b2d35baf5e3b48d000046cf07b0ed))
    ROM_LOAD("pinnode-LPC1313-1_42_0.hex", 0x03c9f000, 0x00011a12, CRC(aa181f92) SHA1(9ba99b641653f7ed56d6020865774ba91e22ad1d))
    ROM_LOAD("tmc2590node-LPC1313-1_42_0.hex", 0x03cb1000, 0x000092c8, CRC(5bbdeda1) SHA1(dc2fd5f8a5248741f906f5171cc4e1467cc3011d))
    ROM_LOAD("tmc5041node-LPC1313-1_42_0.hex", 0x03cbb000, 0x0000a950, CRC(1a4db022) SHA1(b794d601685299028dc0450d36ac9707f6318b0a))
    ROM_LOAD("ws2812node-LPC1313-1_42_0.hex", 0x03cc6000, 0x00009e0c, CRC(af6404e5) SHA1(b991da0c481b30b3370672d7f7a3b56467c7b207))
    ROM_LOAD("ws2812pinnode-LPC1313-1_42_0.hex", 0x03cd0000, 0x0000cb29, CRC(7de6ddde) SHA1(d184ff8c339d546ce2d4ee95572016147d586dee))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x03cdd000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x03cfe000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x03e2a000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x03f91000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x03f94000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x03fb1000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x0401c000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x04032000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x04039000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x04056000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x04069000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x0406d000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x04080000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x040cc000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x04145000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x041a3000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x04296000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x042be000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x042ef000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x04307000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x0430c000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x04344000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x0440a000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x0440b000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x0440f000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEFNV(ff_105, ff_104, "Foo Fighters (Pro 1.05.0)", 2023, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Foo Fighters 1.06.0 - Limited Edition: 1.05's switches, coils and LEDs (the game's device
/ tables, line for line), boards (1, 4, 8, 9), root files and kernel; its own program and
/ conagent, and the node firmware and protocol at 1.44 (1.05: 1.42). 5.0 GB in 974 files, 44 of
/ them ROMs: ff_106h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
ROM_START(ff_106h)
  ROM_REGION(0x0442a000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_44_0.hex", 0x00000000, 0x00010ec1, CRC(3e5b8970) SHA1(f27a8390d122d1186be8679df5279f0b01db164f))
    ROM_LOAD("coil4node-LPC1112_101-1_44_0.hex", 0x00011000, 0x00008784, CRC(8719ea35) SHA1(8798eca8f88445a320effde4e66dd184aa75f7c8))
    ROM_LOAD("coil4node-LPC1112_201-1_44_0.hex", 0x0001a000, 0x00008784, CRC(5c748a39) SHA1(4dbb6170e1773d24c075cd1c5ca734d1d00bd666))
    ROM_LOAD("coil4node-LPC1313-1_44_0.hex", 0x00023000, 0x00010ec1, CRC(34e3eb12) SHA1(0665065271eebe2abdd210684b36ef863744d049))
    ROM_LOAD("conagent", 0x00034000, 0x0003e9cc, CRC(8aee078b) SHA1(81dc98552a3cbae28e7c35ef87de7b11e671c742))
    ROM_LOAD("game", 0x00073000, 0x03bf778c, CRC(15798314) SHA1(3c0bb6e7ce58b5ba3af2a919e0ec0ee91e524414))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_44_0.hex", 0x03c6b000, 0x00009e0c, CRC(2a21228e) SHA1(1ac8ec3657394db54ebb2dfe0d95bbf11d2d1053))
    ROM_LOAD("hdminode-LPC1313-1_44_0.hex", 0x03c75000, 0x000092c8, CRC(93322396) SHA1(155299ef657cc0d30d3cbd616df41fa80ad40d10))
    ROM_LOAD("lcdnode-LPC1113_302-1_44_0.hex", 0x03c7f000, 0x0000bfe5, CRC(0ac48dcb) SHA1(f420f84fd0024f06e82702f424155191efc17eb9))
    ROM_LOAD("magsensornode-LPC812-1_44_0.hex", 0x03c8b000, 0x00008784, CRC(793ec783) SHA1(fab9dfe6f5a89975f1d6585ab6b79f1d8d270a6c))
    ROM_LOAD("node4-LPC1124_303-1_44_0.hex", 0x03c94000, 0x00009e0c, CRC(cf60013b) SHA1(8c2b2fdc46020bd79b6538aaf19399ac0ef67070))
    ROM_LOAD("node4-LPC812-1_44_0.hex", 0x03c9e000, 0x00008784, CRC(33d554e9) SHA1(ed61b21f66f7cd1282389f61f427682ba78829e7))
    ROM_LOAD("pinnode-LPC1112_101-1_44_0.hex", 0x03ca7000, 0x00008784, CRC(0f23fada) SHA1(19a27af74e17def74e53c3872612ebc3b6d1a870))
    ROM_LOAD("pinnode-LPC1112_201-1_44_0.hex", 0x03cb0000, 0x00008784, CRC(5992f694) SHA1(ff68d5dd4169c0f61501b1b17a98819f78911d2d))
    ROM_LOAD("pinnode-LPC1313-1_44_0.hex", 0x03cb9000, 0x00011a12, CRC(f12a1107) SHA1(b4b2de98210272850c89a055575d103a7937026d))
    ROM_LOAD("tmc2590node-LPC1313-1_44_0.hex", 0x03ccb000, 0x000092c8, CRC(061f8e1a) SHA1(bc38f2497f990ba655278afbd06e8069a50c58e4))
    ROM_LOAD("tmc5041node-LPC1313-1_44_0.hex", 0x03cd5000, 0x0000a950, CRC(a8d0e235) SHA1(57f05ea94e6eba02d22980096c474855a16597b9))
    ROM_LOAD("ws2812node-LPC1313-1_44_0.hex", 0x03ce0000, 0x00009e0c, CRC(b694fd76) SHA1(0594864d4945192c68fe6102b61fa95e39d57466))
    ROM_LOAD("ws2812pinnode-LPC1313-1_44_0.hex", 0x03cea000, 0x0000cb29, CRC(7206542e) SHA1(fc28c19aef573d0ea48bfc7ecbd1a8cfc4c50a47))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x03cf7000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x03d18000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x03e44000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x03fab000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x03fae000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x03fcb000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x04036000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x0404c000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x04053000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x04070000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x04083000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x04087000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x0409a000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x040e6000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x0415f000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x041bd000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x042b0000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x042d8000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x04309000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x04321000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x04326000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x0435e000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x04424000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x04425000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x04429000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(ff, 106h, 104h, "Foo Fighters (Limited Edition 1.06.0)", 2023, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Foo Fighters 1.06.0 - Pro: 1.05's switches, coils and LEDs, boards, root files and kernel; its
/ own program and conagent; the other 42 ROMs are the 1.06 LE's (node firmware 1.44). 5.0 GB in
/ 974 files, 44 of them ROMs: ff_106/ or a zip, with boot/zImage. 1.05's backbox speaker lights too
/ (node 7, 820-888)
/-------------------------------------------------------------------*/
SPIKE2_INIT_SPEAKERS(ff_106, "foo_fighters_pro", 888, FLIP_L | FLIP_UR, 600, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 14, 0, 24, 106, 107, 108, 109, 111, 114), SPIKE2_BOARD(7) | SPIKE2_BOARD(12) | SPIKE2_BOARD(13))
ROM_START(ff_106)
  ROM_REGION(0x04419000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_44_0.hex", 0x00000000, 0x00010ec1, CRC(3e5b8970) SHA1(f27a8390d122d1186be8679df5279f0b01db164f))
    ROM_LOAD("coil4node-LPC1112_101-1_44_0.hex", 0x00011000, 0x00008784, CRC(8719ea35) SHA1(8798eca8f88445a320effde4e66dd184aa75f7c8))
    ROM_LOAD("coil4node-LPC1112_201-1_44_0.hex", 0x0001a000, 0x00008784, CRC(5c748a39) SHA1(4dbb6170e1773d24c075cd1c5ca734d1d00bd666))
    ROM_LOAD("coil4node-LPC1313-1_44_0.hex", 0x00023000, 0x00010ec1, CRC(34e3eb12) SHA1(0665065271eebe2abdd210684b36ef863744d049))
    ROM_LOAD("conagent", 0x00034000, 0x0003e9cc, CRC(98a220b3) SHA1(6cd4a2144f8fb8bd16fd8fd15127ed06d7268757))
    ROM_LOAD("game", 0x00073000, 0x03be6ff4, CRC(50869fe0) SHA1(c4255d34ebadaf5a69f16397b8891b5d0290a610))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_44_0.hex", 0x03c5a000, 0x00009e0c, CRC(2a21228e) SHA1(1ac8ec3657394db54ebb2dfe0d95bbf11d2d1053))
    ROM_LOAD("hdminode-LPC1313-1_44_0.hex", 0x03c64000, 0x000092c8, CRC(93322396) SHA1(155299ef657cc0d30d3cbd616df41fa80ad40d10))
    ROM_LOAD("lcdnode-LPC1113_302-1_44_0.hex", 0x03c6e000, 0x0000bfe5, CRC(0ac48dcb) SHA1(f420f84fd0024f06e82702f424155191efc17eb9))
    ROM_LOAD("magsensornode-LPC812-1_44_0.hex", 0x03c7a000, 0x00008784, CRC(793ec783) SHA1(fab9dfe6f5a89975f1d6585ab6b79f1d8d270a6c))
    ROM_LOAD("node4-LPC1124_303-1_44_0.hex", 0x03c83000, 0x00009e0c, CRC(cf60013b) SHA1(8c2b2fdc46020bd79b6538aaf19399ac0ef67070))
    ROM_LOAD("node4-LPC812-1_44_0.hex", 0x03c8d000, 0x00008784, CRC(33d554e9) SHA1(ed61b21f66f7cd1282389f61f427682ba78829e7))
    ROM_LOAD("pinnode-LPC1112_101-1_44_0.hex", 0x03c96000, 0x00008784, CRC(0f23fada) SHA1(19a27af74e17def74e53c3872612ebc3b6d1a870))
    ROM_LOAD("pinnode-LPC1112_201-1_44_0.hex", 0x03c9f000, 0x00008784, CRC(5992f694) SHA1(ff68d5dd4169c0f61501b1b17a98819f78911d2d))
    ROM_LOAD("pinnode-LPC1313-1_44_0.hex", 0x03ca8000, 0x00011a12, CRC(f12a1107) SHA1(b4b2de98210272850c89a055575d103a7937026d))
    ROM_LOAD("tmc2590node-LPC1313-1_44_0.hex", 0x03cba000, 0x000092c8, CRC(061f8e1a) SHA1(bc38f2497f990ba655278afbd06e8069a50c58e4))
    ROM_LOAD("tmc5041node-LPC1313-1_44_0.hex", 0x03cc4000, 0x0000a950, CRC(a8d0e235) SHA1(57f05ea94e6eba02d22980096c474855a16597b9))
    ROM_LOAD("ws2812node-LPC1313-1_44_0.hex", 0x03ccf000, 0x00009e0c, CRC(b694fd76) SHA1(0594864d4945192c68fe6102b61fa95e39d57466))
    ROM_LOAD("ws2812pinnode-LPC1313-1_44_0.hex", 0x03cd9000, 0x0000cb29, CRC(7206542e) SHA1(fc28c19aef573d0ea48bfc7ecbd1a8cfc4c50a47))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x03ce6000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x03d07000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x03e33000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x03f9a000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x03f9d000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x03fba000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x04025000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x0403b000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x04042000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x0405f000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x04072000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x04076000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x04089000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x040d5000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x0414e000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x041ac000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x0429f000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x042c7000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x042f8000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x04310000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x04315000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x0434d000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x04413000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x04414000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x04418000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEFNV(ff_106, ff_104, "Foo Fighters (Pro 1.06.0)", 2023, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Teenage Mutant Ninja Turtles (Stern, 2020) - Limited Edition
/ Deadpool's SDK, system 2.7.0, and its cabinet numbered as Deadpool's (coins 86-89, Fifth 90, Sixth
/ 92, start 83, tournament 84, tilt 91, slam 94, the Lockdown Button 80; the CPU board's 101 on,
/ interlock 124). An upper left flipper on the left button's second leaf (13, EOS 23; coil 8). The
/ pizza disc's motor is two LED channels of the playfield's pinnode (node 9), SPIN DISC CW / CCW,
/ numbered as lamps 143 and 144 (levels). The LEFT SPINNER the program lists has no manual number.
/ The QR scanner (node 4) is an optional board and does not answer; the topper (node 12: lamps
/ 200-212, the Eyeball Servo, coil 30), optional too, is fitted. The Glider Lock Opto (58, active high) reads closed while
/ the glider is empty, and the Van keeps three balls at rest (README: a table's part).
/ 3.26 GB in 1410 files, 44 of them ROMs: tmnt_159h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(tmnt, "turtles_le", 212, FLIP_L | FLIP_UL, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 0, 23, 0, 86, 87, 88, 89, 91, 94), SPIKE2_BOARD(12))
ROM_START(tmnt_159h)
  ROM_REGION(0x00e5c000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(86b6ab61) SHA1(d457fd373dea1e94bb0cedc799ca30d0dae9d320))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(8ab551bd) SHA1(11831dec400d7c693e372bef6c82831fe75b40dc))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(5f205f44) SHA1(782f4051f07a0cbed44be4fe96114ef3d6f4f7e6))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(d7b67622) SHA1(015e0f09bb4a8a4d34d84c44e5f5a0606dca8b23))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(f9ba0476) SHA1(a843a2f4b4cb2b6ea8b16f599863389ae6385bdd))
    ROM_LOAD("game", 0x00071000, 0x0062b874, CRC(b6b2cd85) SHA1(89c916f82269e8a9d8d060ba2708cdec1cef02e5))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x0069d000, 0x00009e0c, CRC(42272e45) SHA1(b84b7933d52eec0fc9cf6002dcab34a8195e24f1))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x006a7000, 0x000092c8, CRC(76de835c) SHA1(611fc0264bf9482fcb85a19d70c2082b8a109286))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x006b1000, 0x0000bfe5, CRC(46e71b90) SHA1(7bf0cecc0609f71611aab81a86a3191c39a0a160))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x006bd000, 0x00008784, CRC(ce3dab72) SHA1(02590a3c142fd817d7635e392912e9eb68ee6fc2))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x006c6000, 0x00009e0c, CRC(d78d81fb) SHA1(a332eda40e6e97eb406616db169a5ad3f7f4b38e))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x006d0000, 0x00008784, CRC(66b6deda) SHA1(f4e9d0a8f215310ed55e02628d00a0b8b165dbe5))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x006d9000, 0x00008784, CRC(13c5d1d3) SHA1(792a24faec416ebe8765fa27d91c8df98332857c))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x006e2000, 0x00008784, CRC(f0e3fda1) SHA1(bf4346b94bcb8a277ef0caaa020d899bf2d4c57c))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x006eb000, 0x00011a12, CRC(64dbbc8d) SHA1(b79aff0c63869801085a46aea552e05edb0c484e))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x006fd000, 0x000092c8, CRC(265a8cf8) SHA1(2aa102b503d08c31165546b01c75b9fa56ebcd99))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x00707000, 0x0000a950, CRC(0d7ddc46) SHA1(efb62617774bb6d74eba92edfff592d43e5de00b))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00712000, 0x00009e0c, CRC(bce3d068) SHA1(d2caabeb853627bd31469556d27a1539dbfedbda))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x0071c000, 0x0000cb29, CRC(cddfad94) SHA1(5d79466287310c1623747848aa5ea4ca190037b4))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00729000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0074a000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00876000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x009dd000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x009e0000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x009fd000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00a68000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00a7e000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00a85000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00aa2000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00ab5000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00ab9000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00acc000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00b18000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00b91000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00bef000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00ce2000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00d0a000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00d3b000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d53000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d58000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00d90000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e56000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e57000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e5b000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(tmnt, 159h, "Teenage Mutant Ninja Turtles (Limited Edition 1.59.0)", 2020, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Teenage Mutant Ninja Turtles (Stern, 2020) - Pro
/ Its own program and conagent (folder turtles_pro; it calls itself TMNT PRO); the other 42 ROMs
/ (node firmware 1.33), the root files and the kernel are the LE 1.59.0's. The LE's cabinet numbers,
/ its upper left flipper (13, EOS 23; coil 8) and boards (1, 8, 9), lamps to 184, without the Van
/ (Van Door 16, Van Diverter 20, Van Enter Opto 57), the glider (its servo, 23; Glider Lock Opto 58;
/ its flashes), Krang (14), the Spin Disc's motor lines (143, 144), Lower Lock 2 (30) and the left
/ spinner. Its own: the Pizza Motor (14), Van Post (20), Ramp Lock (23) and Ramp Stopper CB (100,
/ active high), the Upper Shooter Lane (14) and one Spinner (43); the turtle inserts 72-75 in another
/ order, the Training inserts at 182 and 184, flashes 172, 173 and 178 elsewhere. The topper is the
/ LE's (node 12, lamps to 212). 22 coils, 93
/ switches, 145 LED channels. Six balls, all in the trough: the full trough (the default) starts a
/ game; with five, START runs LOCATING PINBALLS. Named as upstream's are: the LE with h (tmnt_159h),
/ the Pro without. 3.3 GB in 1410 files, 44 of them ROMs: tmnt_159/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(tmnt_159, "turtles_pro", 212, FLIP_L | FLIP_UL, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 0, 23, 0, 86, 87, 88, 89, 91, 94), SPIKE2_BOARD(12))
ROM_START(tmnt_159)
  ROM_REGION(0x00e59000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(86b6ab61) SHA1(d457fd373dea1e94bb0cedc799ca30d0dae9d320))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(8ab551bd) SHA1(11831dec400d7c693e372bef6c82831fe75b40dc))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(5f205f44) SHA1(782f4051f07a0cbed44be4fe96114ef3d6f4f7e6))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(d7b67622) SHA1(015e0f09bb4a8a4d34d84c44e5f5a0606dca8b23))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(ec7c7eae) SHA1(2c73ac36cd96e05a17f84c522e8c092d681a1f6e))
    ROM_LOAD("game", 0x00071000, 0x006288d0, CRC(1d9cc988) SHA1(9af74699c9be1196c1e1f871006a961bbd6471fe))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x0069a000, 0x00009e0c, CRC(42272e45) SHA1(b84b7933d52eec0fc9cf6002dcab34a8195e24f1))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x006a4000, 0x000092c8, CRC(76de835c) SHA1(611fc0264bf9482fcb85a19d70c2082b8a109286))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x006ae000, 0x0000bfe5, CRC(46e71b90) SHA1(7bf0cecc0609f71611aab81a86a3191c39a0a160))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x006ba000, 0x00008784, CRC(ce3dab72) SHA1(02590a3c142fd817d7635e392912e9eb68ee6fc2))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x006c3000, 0x00009e0c, CRC(d78d81fb) SHA1(a332eda40e6e97eb406616db169a5ad3f7f4b38e))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x006cd000, 0x00008784, CRC(66b6deda) SHA1(f4e9d0a8f215310ed55e02628d00a0b8b165dbe5))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x006d6000, 0x00008784, CRC(13c5d1d3) SHA1(792a24faec416ebe8765fa27d91c8df98332857c))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x006df000, 0x00008784, CRC(f0e3fda1) SHA1(bf4346b94bcb8a277ef0caaa020d899bf2d4c57c))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x006e8000, 0x00011a12, CRC(64dbbc8d) SHA1(b79aff0c63869801085a46aea552e05edb0c484e))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x006fa000, 0x000092c8, CRC(265a8cf8) SHA1(2aa102b503d08c31165546b01c75b9fa56ebcd99))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x00704000, 0x0000a950, CRC(0d7ddc46) SHA1(efb62617774bb6d74eba92edfff592d43e5de00b))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x0070f000, 0x00009e0c, CRC(bce3d068) SHA1(d2caabeb853627bd31469556d27a1539dbfedbda))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x00719000, 0x0000cb29, CRC(cddfad94) SHA1(5d79466287310c1623747848aa5ea4ca190037b4))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00726000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00747000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00873000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x009da000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x009dd000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x009fa000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00a65000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00a7b000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00a82000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00a9f000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00ab2000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00ab6000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00ac9000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00b15000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00b8e000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00bec000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00cdf000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00d07000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00d38000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d50000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d55000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00d8d000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e53000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e54000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e58000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(tmnt_159, "Teenage Mutant Ninja Turtles (Pro 1.59.0)", 2020, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Godzilla (Stern, 2021) - Limited Edition
/ System 2.7.0. The cabinet numbered as Aerosmith's (coins 76-79, start 73, tilt
/ 81, slam 84, the Action Button 70 on the lockdown bar) and the CPU board's 101 on (interlock
/ 125). An upper left flipper on the left button's second leaf (13, EOS 23; coil 8). The building
/ is a stepper on node 10 (Motor Reference 1), a linear axis homed at Building Down (56): PinMAME's
/ mech 0, in steps from home. The shield motor (coil 12) has its Open and Closed optos (41, 42)
/ on the playfield, which the table drives. The backbox speaker lights are lamps 620-688 (node 7,
/ an optional board fitted here), the topper's 200-309 (node 12, optional, fitted: with it the game
/ has a topper rule and a challenge); the ETopper's (2000 on, node 14, optional) are no lamps. 5.8 GB
/ in 1954 files, 44 of them ROMs: godzilla_114h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(godzilla, "godzilla_le", 688, FLIP_L | FLIP_UL, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 0, 23, 0, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(godzilla_114h)
  ROM_REGION(0x00fc1000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(1229b454) SHA1(43842de0f693672556a766258b0f6533a233af27))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(d9f1ec7d) SHA1(89b6d41155168ca4df5246180fd401172140174d))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(be8e2a7f) SHA1(857c7718d66c3f74a0154aee5b8c48549e4a451d))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(2fbeaf57) SHA1(5774bdeb2439a7462c8c68f30a138879fbd1f246))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(6866d590) SHA1(102a68a615c85101fbf0d13546f69a17934721c8))
    ROM_LOAD("game", 0x00071000, 0x00790834, CRC(3f0128d8) SHA1(ff927e31fdf2fdd735e07cd386f38ca279c01435))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00802000, 0x00009e0c, CRC(7ee83a90) SHA1(357ee38e526df506341287f8df4036b04961c5b0))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x0080c000, 0x000092c8, CRC(890a757a) SHA1(875a97d1d6c5c7db7b3d396bd7bcedc0f6c9a922))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00816000, 0x0000bfe5, CRC(c3986feb) SHA1(1ffa7fb4d0ee274e4a8e0983fafc4224384014a5))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00822000, 0x00008784, CRC(944d310e) SHA1(7e0f65ec1e487ac20b8c00aed28efc385c884ab6))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x0082b000, 0x00009e0c, CRC(4f4ce860) SHA1(763777c17ea1addd94a09bbecec1daa9b79721dd))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00835000, 0x00008784, CRC(08bdd73d) SHA1(01a79e4eb7d383ecafa050fc9b7a41eff79b0756))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0083e000, 0x00008784, CRC(c948e692) SHA1(4d58306f9cdd9f8c73eb094b128dd23c8593fa1d))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00847000, 0x00008784, CRC(fbd73806) SHA1(4b740fd68c4daa2115ba1ed609037f038f176ce8))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x00850000, 0x00011a12, CRC(0f4d550d) SHA1(0f6ea65a8a13975ef4a9da85c447eb92b0b46589))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x00862000, 0x000092c8, CRC(0f3b3ebb) SHA1(7b7d556a439f4761d5bb651d73de054f038a33cd))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0086c000, 0x0000a950, CRC(954ea5fb) SHA1(ee6c22a13bc46995ce946a4355425e616e16f97b))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00877000, 0x00009e0c, CRC(b7318a8e) SHA1(50b0a21ef231d85e3c6dac7f9ffe8f291e4338a8))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x00881000, 0x0000cb29, CRC(2568c222) SHA1(c14c7517530055ed3993284bb85c7cc316a9af43))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0088e000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x008af000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x009db000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00b42000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00b45000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00b62000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00bcd000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00be3000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00bea000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00c07000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00c1a000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00c1e000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00c31000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00c7d000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00cf6000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00d54000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00e47000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00e6f000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00ea0000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00eb8000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00ebd000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00ef5000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00fbb000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00fbc000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00fc0000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(godzilla, 114h, "Godzilla (Limited Edition 1.14.0)", 2021, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Godzilla 1.15.0: 1.14's switches, coils and LEDs (the game's device tables, harness), boards
/ (1, 4, 8, 9, 10; the building's stepper set up the same), root files and kernel; its own
/ program, conagent, image.bin and 5 LCD scenes, and node firmware 1.35 (1.14: 1.33). 5.8 GB in
/ 1954 files, 44 of them ROMs: godzilla_115h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
ROM_START(godzilla_115h)
  ROM_REGION(0x00fc4000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_35_0.hex", 0x00000000, 0x00011a12, CRC(4f9c497d) SHA1(b15536cc54b4c595bae84f9b09281469701c7d50))
    ROM_LOAD("coil4node-LPC1112_101-1_35_0.hex", 0x00012000, 0x00008784, CRC(975098b9) SHA1(60345a948f14b933f599845c61aa472ce1bbfddb))
    ROM_LOAD("coil4node-LPC1112_201-1_35_0.hex", 0x0001b000, 0x00008784, CRC(69347992) SHA1(b13b5f201efad3112dd894d5b03f3b5990e5ea4f))
    ROM_LOAD("coil4node-LPC1313-1_35_0.hex", 0x00024000, 0x00011a12, CRC(a05d3b0a) SHA1(6a57b667cd9d1227741f831dba58b74997f1bbc3))
    ROM_LOAD("conagent", 0x00036000, 0x0003cd88, CRC(576ae9d6) SHA1(b6b117e0cc09c7cc81a06f312c6cc31293929ba1))
    ROM_LOAD("game", 0x00073000, 0x007903cc, CRC(4d3aeb58) SHA1(cba7fb2d5bca5a833d5a2b45bc18211994c228fe))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_35_0.hex", 0x00804000, 0x00009e0c, CRC(628a0af8) SHA1(11529382a8c250c95a0998efa5a0fd3994648e33))
    ROM_LOAD("hdminode-LPC1313-1_35_0.hex", 0x0080e000, 0x000092c8, CRC(86b42cdd) SHA1(5b00d1768aea2e8f05bbbe3ee20627c69ffae974))
    ROM_LOAD("lcdnode-LPC1113_302-1_35_0.hex", 0x00818000, 0x0000bfe5, CRC(0baeaad2) SHA1(3ebe6795d50e651fe0569ac96fe55d5d323a8efa))
    ROM_LOAD("magsensornode-LPC812-1_35_0.hex", 0x00824000, 0x00008784, CRC(461563a2) SHA1(929f16ca6f9a5335b2b9e0eb498adefbafbbc326))
    ROM_LOAD("node4-LPC1124_303-1_35_0.hex", 0x0082d000, 0x00009e0c, CRC(030c7c0e) SHA1(1d5f3e80076270d9037e2480347a23b2a53ba81a))
    ROM_LOAD("node4-LPC812-1_35_0.hex", 0x00837000, 0x00008784, CRC(5192f002) SHA1(ac7feaccfcbdd3eabd64c51c041b77ce9cf00112))
    ROM_LOAD("pinnode-LPC1112_101-1_35_0.hex", 0x00840000, 0x00008784, CRC(29781f92) SHA1(544621988dc0865b31d7ade62ebeb7434720d1b1))
    ROM_LOAD("pinnode-LPC1112_201-1_35_0.hex", 0x00849000, 0x00008784, CRC(724d9fce) SHA1(1d321d4b2e54901709a03708724f6efbdc3aa34b))
    ROM_LOAD("pinnode-LPC1313-1_35_0.hex", 0x00852000, 0x00012556, CRC(160a92e8) SHA1(92c5aaa0c7ed40250efb0283028893849bf25ef0))
    ROM_LOAD("tmc2590node-LPC1313-1_35_0.hex", 0x00865000, 0x000092c8, CRC(6837a5d0) SHA1(21d1684799724b21fbb95615475869349a1b73f2))
    ROM_LOAD("tmc5041node-LPC1313-1_35_0.hex", 0x0086f000, 0x0000a950, CRC(0bf2c8f0) SHA1(d2cf578064a7bef62cc4bcf2d566a21c64396e1a))
    ROM_LOAD("ws2812node-LPC1313-1_35_0.hex", 0x0087a000, 0x00009e0c, CRC(9a77216d) SHA1(e45a0c7f9f2aa012b6c0133d97829a6659b5bc60))
    ROM_LOAD("ws2812pinnode-LPC1313-1_35_0.hex", 0x00884000, 0x0000cb29, CRC(b414885c) SHA1(4652bbcd2bb7c13da4ba9f23225fe955612c538b))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00891000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x008b2000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x009de000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00b45000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00b48000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00b65000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00bd0000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00be6000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00bed000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00c0a000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00c1d000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00c21000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00c34000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00c80000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00cf9000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00d57000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00e4a000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00e72000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00ea3000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00ebb000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00ec0000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00ef8000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00fbe000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00fbf000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00fc3000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(godzilla, 115h, 114h, "Godzilla (Limited Edition 1.15.0)", 2021, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Godzilla 1.16.0: 1.14's switches, coils and LEDs (the game's device tables, harness), boards
/ (1, 4, 8, 9, 10; the building's stepper set up the same), root files and kernel; its own
/ program, conagent, image.bin and 5 LCD scenes, and node firmware 1.36 (1.14: 1.33). The Pro of
/ the same version is godzilla_116, below. 5.8 GB in 1954 files, 44 of them ROMs: godzilla_116h/
/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
ROM_START(godzilla_116h)
  ROM_REGION(0x00fcb000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_36_0.hex", 0x00000000, 0x00011a12, CRC(61e9f9a5) SHA1(a09ece1a4e17cf901e667e83e8f5ba2782155429))
    ROM_LOAD("coil4node-LPC1112_101-1_36_0.hex", 0x00012000, 0x00008784, CRC(342bcc3c) SHA1(c3d2e4cb8b0f31e39eb51b3a0b76832e21bc974b))
    ROM_LOAD("coil4node-LPC1112_201-1_36_0.hex", 0x0001b000, 0x00008784, CRC(71c0b0c7) SHA1(bf9fd8acef51d42b7f291c9ca7408fcfbe41a4ef))
    ROM_LOAD("coil4node-LPC1313-1_36_0.hex", 0x00024000, 0x00011a12, CRC(4906f5d7) SHA1(67993318fb00d0f2977ceaefeba51b04bbaa64f9))
    ROM_LOAD("conagent", 0x00036000, 0x0003cd88, CRC(8be0d25b) SHA1(8d0fd5221db5ac337a4cf27b79da1d2fb8f81c0a))
    ROM_LOAD("game", 0x00073000, 0x0079812c, CRC(d03e8d98) SHA1(ea8c6d36f130bfe1421b36c0a071bc66c9be4e99))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_36_0.hex", 0x0080c000, 0x00009e0c, CRC(61164756) SHA1(d54420206a9c9645e1a4f23d8ec2ee0e9ffe3258))
    ROM_LOAD("hdminode-LPC1313-1_36_0.hex", 0x00816000, 0x000092c8, CRC(ece910af) SHA1(2571400f635bf5daad6f445e52153faca5cc1f00))
    ROM_LOAD("lcdnode-LPC1113_302-1_36_0.hex", 0x00820000, 0x0000bfe5, CRC(e55e01a0) SHA1(053190e9fc7f8a6f39561e3f2db2984a1a69de3a))
    ROM_LOAD("magsensornode-LPC812-1_36_0.hex", 0x0082c000, 0x00008784, CRC(ebe63c67) SHA1(c958d24d0e38de4b78d589129a95fa4f4eccb749))
    ROM_LOAD("node4-LPC1124_303-1_36_0.hex", 0x00835000, 0x00009e0c, CRC(b31b3dae) SHA1(97f9245b3bd39cc2d607660cf9154fe2767e2615))
    ROM_LOAD("node4-LPC812-1_36_0.hex", 0x0083f000, 0x00008784, CRC(01741683) SHA1(28352277c17b3051e468bc4194b28893407e3398))
    ROM_LOAD("pinnode-LPC1112_101-1_36_0.hex", 0x00848000, 0x00008784, CRC(e15b24ba) SHA1(d173479571a9e9a4b2dfbab4bac7a07a42060ba3))
    ROM_LOAD("pinnode-LPC1112_201-1_36_0.hex", 0x00851000, 0x00008784, CRC(36b5bf3b) SHA1(afbdc29f855e4e70886d6d0eebf28e2cdcc79457))
    ROM_LOAD("pinnode-LPC1313-1_36_0.hex", 0x0085a000, 0x00012556, CRC(23be0d42) SHA1(b522c1c8e8b5dd1753832b4362fea23f0ffc89df))
    ROM_LOAD("tmc2590node-LPC1313-1_36_0.hex", 0x0086d000, 0x000092c8, CRC(da790912) SHA1(82417f0231e1bbd06b031eb2021ee3d5bd395f54))
    ROM_LOAD("tmc5041node-LPC1313-1_36_0.hex", 0x00877000, 0x0000a950, CRC(8ced37db) SHA1(35f026a6d816f2fe98ac65549e4f540f18b23ef1))
    ROM_LOAD("ws2812node-LPC1313-1_36_0.hex", 0x00882000, 0x00009e0c, CRC(c7141a46) SHA1(736ffef6b1d99e26d1fe15e3abeeac4ca20cd87e))
    ROM_LOAD("ws2812pinnode-LPC1313-1_36_0.hex", 0x0088c000, 0x0000bfe5, CRC(aa95a7f3) SHA1(7bf2e977019cdceefd124c8b12fe496dc13ff75d))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00898000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x008b9000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x009e5000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00b4c000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00b4f000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00b6c000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00bd7000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00bed000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00bf4000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00c11000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00c24000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00c28000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00c3b000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00c87000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00d00000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00d5e000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00e51000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00e79000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00eaa000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00ec2000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00ec7000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00eff000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00fc5000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00fc6000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00fca000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(godzilla, 116h, 114h, "Godzilla (Limited Edition 1.16.0)", 2021, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Godzilla 1.17.0: 1.14's switches, coils and LEDs (its device list is 1.16.0's line for line),
/ boards (1, 4, 8, 9, 10; the building's stepper set up the same), root files and kernel; its own
/ program, conagent, image.bin and 10 LCD scenes of 1.16's changed, 63 pictures more, and node
/ firmware 1.44 (1.16: 1.36), the first set with it. The Pro of the same version is godzilla_117,
/ below. 5.8 GB in 2017 files, 44 of them ROMs: godzilla_117h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
ROM_START(godzilla_117h)
  ROM_REGION(0x00f9e000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_44_0.hex", 0x00000000, 0x00010ec1, CRC(f84da621) SHA1(c3ba8d1b8bd1a2f52125eee97e19e5ed8a28f679))
    ROM_LOAD("coil4node-LPC1112_101-1_44_0.hex", 0x00011000, 0x00008784, CRC(14f6cfd0) SHA1(3c328d36d27aff55769c66badb0bb70988d7fa03))
    ROM_LOAD("coil4node-LPC1112_201-1_44_0.hex", 0x0001a000, 0x00008784, CRC(dd6b6564) SHA1(fddecd17065ec4e356fce66dbf9c6718f9ce9a02))
    ROM_LOAD("coil4node-LPC1313-1_44_0.hex", 0x00023000, 0x00010ec1, CRC(ff0074c2) SHA1(aa489be3f94d4d357142a2c486593483a1322113))
    ROM_LOAD("conagent", 0x00034000, 0x0003e9cc, CRC(3bfa7bde) SHA1(b939cfe0356a3c1835cc5a84e921d3bcc0ae2040))
    ROM_LOAD("game", 0x00073000, 0x0076b1ec, CRC(cd056cb4) SHA1(4e007210a036efc47f71c413b68a5ce03d07a8cb))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_44_0.hex", 0x007df000, 0x00009e0c, CRC(4c3c19e0) SHA1(761f3d3e6cd98ffdb7850741ab06435937d6c0fd))
    ROM_LOAD("hdminode-LPC1313-1_44_0.hex", 0x007e9000, 0x000092c8, CRC(8fe22aa4) SHA1(192c41f8d8fee619171f10f8dea54519f8c60a54))
    ROM_LOAD("lcdnode-LPC1113_302-1_44_0.hex", 0x007f3000, 0x0000bfe5, CRC(43f71bbf) SHA1(de56b8aa9b40f1e01e27e1e3440b1a1f7b9e205c))
    ROM_LOAD("magsensornode-LPC812-1_44_0.hex", 0x007ff000, 0x00008784, CRC(039a756c) SHA1(871556c108419e143f575408f908834f1c4c4e1b))
    ROM_LOAD("node4-LPC1124_303-1_44_0.hex", 0x00808000, 0x00009e0c, CRC(ea88cf03) SHA1(cbe43009eada7ff7d60d100e6448b5a0c8fe80cb))
    ROM_LOAD("node4-LPC812-1_44_0.hex", 0x00812000, 0x00008784, CRC(b931dd3f) SHA1(fdb37120aa4e039e8f34aa0e1ce39beb61b8efcb))
    ROM_LOAD("pinnode-LPC1112_101-1_44_0.hex", 0x0081b000, 0x00008784, CRC(eac45b1c) SHA1(03fd46ef163bea1fac2c3e938c63b327f279daed))
    ROM_LOAD("pinnode-LPC1112_201-1_44_0.hex", 0x00824000, 0x00008784, CRC(c3707810) SHA1(0bf1ab8354197c87646138c08a11a7763aad77cc))
    ROM_LOAD("pinnode-LPC1313-1_44_0.hex", 0x0082d000, 0x00011a12, CRC(5b6f756a) SHA1(4d98388ba6ed83f753e8f8002c55436281bbef03))
    ROM_LOAD("tmc2590node-LPC1313-1_44_0.hex", 0x0083f000, 0x000092c8, CRC(180b88e9) SHA1(e59ff2349095145a01bc2f2a233f7ed05001738c))
    ROM_LOAD("tmc5041node-LPC1313-1_44_0.hex", 0x00849000, 0x0000a950, CRC(917b90ef) SHA1(86007748f6433bd3b30014a53e0d3353d6a1e781))
    ROM_LOAD("ws2812node-LPC1313-1_44_0.hex", 0x00854000, 0x00009e0c, CRC(75694b0c) SHA1(092613f19de6ed1ac4b75e4dd712b273097dd5b4))
    ROM_LOAD("ws2812pinnode-LPC1313-1_44_0.hex", 0x0085e000, 0x0000cb29, CRC(beef2c0a) SHA1(9cdd8b6d7141dde7233b2d532b0bcd300c531aba))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0086b000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0088c000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x009b8000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00b1f000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00b22000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00b3f000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00baa000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00bc0000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00bc7000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00be4000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00bf7000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00bfb000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00c0e000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00c5a000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00cd3000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00d31000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00e24000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00e4c000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00e7d000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00e95000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00e9a000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00ed2000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00f98000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00f99000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00f9d000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(godzilla, 117h, 114h, "Godzilla (Limited Edition 1.17.0)", 2021, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Godzilla (Stern, 2021) - Pro
/ Its own program and conagent (folder godzilla_pro; it calls itself GODZILLA PRO and has the
/ alert "PRE/LE CODE PRESENT ON PRO GAME"), image.bin and 6 LCD scenes; the other 42 ROMs (node
/ firmware 1.36), the root files and the kernel are the LE 1.16.0's. The LE's cabinet numbers
/ (coins 76-79, start 73, tilt 81, slam 84, Action Button 70; the CPU board's 101 on, interlock
/ 125) and upper left flipper (13, EOS 23; coil 8), without the stepper board (node 10: no
/ building, Building Up/Down 55, 56, so no mechs), the shield motor (12; its optos 41, 42, and the
/ Shield Target Center, 39), the bridge (13), the Mechagodzilla magnet (17; Godzilla Magnet Fired
/ Virtual is 41) and the VUK (18; its optos 63, 64); lamps 144-146, 173, 174, 181, 182 go, 37 is
/ the Right Spinner. 14 coils, 87 switches, 584 LED channels, lamps to 180 and the topper's (12)
/ 200-309, as the LE's; boards 1, 4, 8, 9. The
/ set is named as upstream's are: a Limited Edition with h (godzilla_116h), the Pro without. 5.8
/ GB in 1954 files, 44 of them ROMs: godzilla_116/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(godzilla_116, "godzilla_pro", 688, FLIP_L | FLIP_UL, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 0, 23, 0, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(godzilla_116)
  ROM_REGION(0x00fbe000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_36_0.hex", 0x00000000, 0x00011a12, CRC(61e9f9a5) SHA1(a09ece1a4e17cf901e667e83e8f5ba2782155429))
    ROM_LOAD("coil4node-LPC1112_101-1_36_0.hex", 0x00012000, 0x00008784, CRC(342bcc3c) SHA1(c3d2e4cb8b0f31e39eb51b3a0b76832e21bc974b))
    ROM_LOAD("coil4node-LPC1112_201-1_36_0.hex", 0x0001b000, 0x00008784, CRC(71c0b0c7) SHA1(bf9fd8acef51d42b7f291c9ca7408fcfbe41a4ef))
    ROM_LOAD("coil4node-LPC1313-1_36_0.hex", 0x00024000, 0x00011a12, CRC(4906f5d7) SHA1(67993318fb00d0f2977ceaefeba51b04bbaa64f9))
    ROM_LOAD("conagent", 0x00036000, 0x0003cd88, CRC(b0d6091e) SHA1(134ef3db75791d9a3f1e4d2cd9048ce5d387b36d))
    ROM_LOAD("game", 0x00073000, 0x0078baf4, CRC(91f32c16) SHA1(c9fbe1ba3a4f83a93259402fa2abee8f2bdafdb7))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_36_0.hex", 0x007ff000, 0x00009e0c, CRC(61164756) SHA1(d54420206a9c9645e1a4f23d8ec2ee0e9ffe3258))
    ROM_LOAD("hdminode-LPC1313-1_36_0.hex", 0x00809000, 0x000092c8, CRC(ece910af) SHA1(2571400f635bf5daad6f445e52153faca5cc1f00))
    ROM_LOAD("lcdnode-LPC1113_302-1_36_0.hex", 0x00813000, 0x0000bfe5, CRC(e55e01a0) SHA1(053190e9fc7f8a6f39561e3f2db2984a1a69de3a))
    ROM_LOAD("magsensornode-LPC812-1_36_0.hex", 0x0081f000, 0x00008784, CRC(ebe63c67) SHA1(c958d24d0e38de4b78d589129a95fa4f4eccb749))
    ROM_LOAD("node4-LPC1124_303-1_36_0.hex", 0x00828000, 0x00009e0c, CRC(b31b3dae) SHA1(97f9245b3bd39cc2d607660cf9154fe2767e2615))
    ROM_LOAD("node4-LPC812-1_36_0.hex", 0x00832000, 0x00008784, CRC(01741683) SHA1(28352277c17b3051e468bc4194b28893407e3398))
    ROM_LOAD("pinnode-LPC1112_101-1_36_0.hex", 0x0083b000, 0x00008784, CRC(e15b24ba) SHA1(d173479571a9e9a4b2dfbab4bac7a07a42060ba3))
    ROM_LOAD("pinnode-LPC1112_201-1_36_0.hex", 0x00844000, 0x00008784, CRC(36b5bf3b) SHA1(afbdc29f855e4e70886d6d0eebf28e2cdcc79457))
    ROM_LOAD("pinnode-LPC1313-1_36_0.hex", 0x0084d000, 0x00012556, CRC(23be0d42) SHA1(b522c1c8e8b5dd1753832b4362fea23f0ffc89df))
    ROM_LOAD("tmc2590node-LPC1313-1_36_0.hex", 0x00860000, 0x000092c8, CRC(da790912) SHA1(82417f0231e1bbd06b031eb2021ee3d5bd395f54))
    ROM_LOAD("tmc5041node-LPC1313-1_36_0.hex", 0x0086a000, 0x0000a950, CRC(8ced37db) SHA1(35f026a6d816f2fe98ac65549e4f540f18b23ef1))
    ROM_LOAD("ws2812node-LPC1313-1_36_0.hex", 0x00875000, 0x00009e0c, CRC(c7141a46) SHA1(736ffef6b1d99e26d1fe15e3abeeac4ca20cd87e))
    ROM_LOAD("ws2812pinnode-LPC1313-1_36_0.hex", 0x0087f000, 0x0000bfe5, CRC(aa95a7f3) SHA1(7bf2e977019cdceefd124c8b12fe496dc13ff75d))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0088b000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x008ac000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x009d8000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00b3f000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00b42000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00b5f000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00bca000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00be0000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00be7000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00c04000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00c17000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00c1b000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00c2e000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00c7a000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00cf3000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00d51000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00e44000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00e6c000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00e9d000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00eb5000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00eba000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00ef2000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00fb8000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00fb9000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00fbd000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(godzilla_116, "Godzilla (Pro 1.16.0)", 2021, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Godzilla 1.17.0 - Pro: the switches, coils, LEDs and boards of the Pro 1.16.0 (the device lists are
/ the same line for line), so its cabinet and lamps; its own program, conagent, image.bin and 6 LCD
/ scenes, the rest the LE 1.17.0's. 5.8 GB in 2017 files, 44 of them ROMs: godzilla_117/ or a zip,
/ with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(godzilla_117, "godzilla_pro", 688, FLIP_L | FLIP_UL, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 0, 23, 0, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(godzilla_117)
  ROM_REGION(0x00f9a000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_44_0.hex", 0x00000000, 0x00010ec1, CRC(f84da621) SHA1(c3ba8d1b8bd1a2f52125eee97e19e5ed8a28f679))
    ROM_LOAD("coil4node-LPC1112_101-1_44_0.hex", 0x00011000, 0x00008784, CRC(14f6cfd0) SHA1(3c328d36d27aff55769c66badb0bb70988d7fa03))
    ROM_LOAD("coil4node-LPC1112_201-1_44_0.hex", 0x0001a000, 0x00008784, CRC(dd6b6564) SHA1(fddecd17065ec4e356fce66dbf9c6718f9ce9a02))
    ROM_LOAD("coil4node-LPC1313-1_44_0.hex", 0x00023000, 0x00010ec1, CRC(ff0074c2) SHA1(aa489be3f94d4d357142a2c486593483a1322113))
    ROM_LOAD("conagent", 0x00034000, 0x0003e9cc, CRC(a1efb373) SHA1(e1383e346f9fcdd02143f285d1e213caba5a716c))
    ROM_LOAD("game", 0x00073000, 0x00767f2c, CRC(7a812428) SHA1(1cdd730ed59c5ba34ebefb61fea5892c039bc2f5))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_44_0.hex", 0x007db000, 0x00009e0c, CRC(4c3c19e0) SHA1(761f3d3e6cd98ffdb7850741ab06435937d6c0fd))
    ROM_LOAD("hdminode-LPC1313-1_44_0.hex", 0x007e5000, 0x000092c8, CRC(8fe22aa4) SHA1(192c41f8d8fee619171f10f8dea54519f8c60a54))
    ROM_LOAD("lcdnode-LPC1113_302-1_44_0.hex", 0x007ef000, 0x0000bfe5, CRC(43f71bbf) SHA1(de56b8aa9b40f1e01e27e1e3440b1a1f7b9e205c))
    ROM_LOAD("magsensornode-LPC812-1_44_0.hex", 0x007fb000, 0x00008784, CRC(039a756c) SHA1(871556c108419e143f575408f908834f1c4c4e1b))
    ROM_LOAD("node4-LPC1124_303-1_44_0.hex", 0x00804000, 0x00009e0c, CRC(ea88cf03) SHA1(cbe43009eada7ff7d60d100e6448b5a0c8fe80cb))
    ROM_LOAD("node4-LPC812-1_44_0.hex", 0x0080e000, 0x00008784, CRC(b931dd3f) SHA1(fdb37120aa4e039e8f34aa0e1ce39beb61b8efcb))
    ROM_LOAD("pinnode-LPC1112_101-1_44_0.hex", 0x00817000, 0x00008784, CRC(eac45b1c) SHA1(03fd46ef163bea1fac2c3e938c63b327f279daed))
    ROM_LOAD("pinnode-LPC1112_201-1_44_0.hex", 0x00820000, 0x00008784, CRC(c3707810) SHA1(0bf1ab8354197c87646138c08a11a7763aad77cc))
    ROM_LOAD("pinnode-LPC1313-1_44_0.hex", 0x00829000, 0x00011a12, CRC(5b6f756a) SHA1(4d98388ba6ed83f753e8f8002c55436281bbef03))
    ROM_LOAD("tmc2590node-LPC1313-1_44_0.hex", 0x0083b000, 0x000092c8, CRC(180b88e9) SHA1(e59ff2349095145a01bc2f2a233f7ed05001738c))
    ROM_LOAD("tmc5041node-LPC1313-1_44_0.hex", 0x00845000, 0x0000a950, CRC(917b90ef) SHA1(86007748f6433bd3b30014a53e0d3353d6a1e781))
    ROM_LOAD("ws2812node-LPC1313-1_44_0.hex", 0x00850000, 0x00009e0c, CRC(75694b0c) SHA1(092613f19de6ed1ac4b75e4dd712b273097dd5b4))
    ROM_LOAD("ws2812pinnode-LPC1313-1_44_0.hex", 0x0085a000, 0x0000cb29, CRC(beef2c0a) SHA1(9cdd8b6d7141dde7233b2d532b0bcd300c531aba))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00867000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00888000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x009b4000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00b1b000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00b1e000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00b3b000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00ba6000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00bbc000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00bc3000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00be0000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00bf3000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00bf7000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00c0a000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00c56000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00ccf000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00d2d000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00e20000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00e48000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00e79000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00e91000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00e96000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00ece000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00f94000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00f95000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00f99000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEFNV(godzilla_117, godzilla_116, "Godzilla (Pro 1.17.0)", 2021, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Metallica Remastered (Stern, 2024) - Premium / Limited Edition
/ One code for the Premium and the LE (folder metallica_spike; the game calls itself METALLICA
/ REMASTERED LE and stops on a Pro: "PRE/LE CODE PRESENT ON PRO GAME"). The cabinet of D&D and
/ King Kong: coins 96 (left), 97 (right), 98 (center), 99 (fourth; Fifth 100, Sixth 102), start 93,
/ tournament 94, Action Button 90, ticket notch 103, tilt 101, slam 104; the CPU board's
/ 1001-1024, interlock 1024. Two flippers. Six balls. Boards: cabinet (1), QR scanner (4), lower,
/ upper and middle playfield (8, 9, 11) and the hammer's magnet sensor (10). Lamps to 217 (the
/ cabinet board's GI), the backbox speaker lights 220-288 (node 7) and the cabinet's expression
/ lighting 300-587 (node 2), both optional boards fitted here, as is the topper (node 12: 600-725;
/ with it the game has the And Justice For All Multiball).
/ 10.2 GB in 566 files, 44 of them ROMs (the program alone 112 MB): mtlr_104h/ or a zip, with
/ boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(mtlr, "metallica_spike", 725, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(2) | SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(mtlr_104h)
  ROM_REGION(0x077df000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(6359e26b) SHA1(227cda44e75541866b3fac7c083ba6cd4ab6f0ac))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(e2637960) SHA1(c15b0f36f6452d6f7dd7aef0ecf4fa996b27f259))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(9cf8ef2e) SHA1(f4fa598a98300dfa66405d09c3ada6b051aaf81f))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(6a9355ad) SHA1(e84973a6e010ba388d98d13f78abd4e0882678d0))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(fb015044) SHA1(135f0f1836592f8de08f015685d1f87332a97d78))
    ROM_LOAD("game", 0x00071000, 0x06fae1ac, CRC(1097db0b) SHA1(db62753b2f8a70806633d08f0faf4f306221ac55))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x07020000, 0x00009e0c, CRC(81949cc3) SHA1(869c678f379c84a14eb2a9e6560cd0755f8d7c45))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x0702a000, 0x000092c8, CRC(178ad15c) SHA1(12aebef2ede8f2e8284446e0c686e102c4b73d72))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x07034000, 0x0000bfe5, CRC(8a10e09c) SHA1(57fd579f27888c81afff7c5d2b2fbb8bba9446dc))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x07040000, 0x00008784, CRC(531f72e2) SHA1(5a617981c1f789e64f114365a9b5ee4df517e167))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x07049000, 0x00009e0c, CRC(6d113c10) SHA1(650347c5cbb9206daa54c3789354fac4a12d0a99))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x07053000, 0x00008784, CRC(2a5984b9) SHA1(e0440957f5b7da1f76d1af6c2e36eb00d743e29f))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0705c000, 0x00008784, CRC(065e6eae) SHA1(3dd1e48ad972c5cd13e369f3d6bef810416756ac))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x07065000, 0x00008784, CRC(8e816500) SHA1(75e9f8156820f9ca6f1e3d3d838cdf61b5e5d387))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0706e000, 0x00011a12, CRC(fa185aa7) SHA1(d437f785a180671d891d4f08500b59329e986a64))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x07080000, 0x000092c8, CRC(e8091207) SHA1(a5e8d8f1730d87b98f91553899fddddec34f2c5e))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0708a000, 0x0000a950, CRC(737272c6) SHA1(cbffef6849c9e1bdc0072a850a90f6b952f428f9))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x07095000, 0x00009e0c, CRC(e5f3c9fd) SHA1(e376c43a24d68099aac71ffa59a7d3e4505d8df4))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x0709f000, 0x0000cb29, CRC(f5d2561c) SHA1(37b5ce74cf698ffe7e447cbcf7e1e0145a1e71a6))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x070ac000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x070cd000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x071f9000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x07360000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x07363000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x07380000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x073eb000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x07401000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x07408000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x07425000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x07438000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x0743c000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x0744f000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x0749b000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x07514000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x07572000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x07665000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x0768d000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x076be000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x076d6000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x076db000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x07713000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x077d9000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x077da000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x077de000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(mtlr, 104h, "Metallica Remastered (Limited Edition 1.04.0)", 2024, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Metallica Remastered 1.05.0: 1.04's switches, coils and LEDs (the game's device tables, harness),
/ boards (1, 4, 8, 9, 10, 11) and root files; its own program and conagent; node firmware 1.42.
/ 10.2 GB in 566 files, 44 of them ROMs: mtlr_105h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
ROM_START(mtlr_105h)
  ROM_REGION(0x077e2000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_42_0.hex", 0x00000000, 0x00010ec1, CRC(d8d4e2b0) SHA1(497ad4a3ea1e41c10f5d17b1cd4f4d1ef74f8e63))
    ROM_LOAD("coil4node-LPC1112_101-1_42_0.hex", 0x00011000, 0x00008784, CRC(c129b1c0) SHA1(6e1eabd36edfb833450b512ce36c3728b87ab1ca))
    ROM_LOAD("coil4node-LPC1112_201-1_42_0.hex", 0x0001a000, 0x00008784, CRC(3718940c) SHA1(4a671b6f7c7dad699881f9d764d0a2b162bd30ad))
    ROM_LOAD("coil4node-LPC1313-1_42_0.hex", 0x00023000, 0x00010ec1, CRC(a10bc346) SHA1(61e82d641ad81b5682952c3282d27df981113e66))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(75cf9935) SHA1(3f6f0301ad73183ef81bee71879bdc180d757e13))
    ROM_LOAD("game", 0x00071000, 0x06fb1b84, CRC(a02109fc) SHA1(a33a1fb70361c2d25cd7aac92f6ff6c1c7d276a6))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_42_0.hex", 0x07023000, 0x00009e0c, CRC(f493ae54) SHA1(6a510f56bc5d2692d5e748ba0380e6e3d0dfbcdf))
    ROM_LOAD("hdminode-LPC1313-1_42_0.hex", 0x0702d000, 0x000092c8, CRC(7f32e835) SHA1(805e989ffefb69181c17c252372651238e893579))
    ROM_LOAD("lcdnode-LPC1113_302-1_42_0.hex", 0x07037000, 0x0000bfe5, CRC(b2b0c363) SHA1(aa96a88fa2169171616daefccd71f41350611503))
    ROM_LOAD("magsensornode-LPC812-1_42_0.hex", 0x07043000, 0x00008784, CRC(4391410e) SHA1(a47c91709b0902fd602f6ca407897473012ca3cb))
    ROM_LOAD("node4-LPC1124_303-1_42_0.hex", 0x0704c000, 0x00009e0c, CRC(f8ef0edd) SHA1(620e9c0e82521ff7df5b289a3d018b25a2f0cb88))
    ROM_LOAD("node4-LPC812-1_42_0.hex", 0x07056000, 0x00008784, CRC(0dfabb15) SHA1(62654f3ef014bb283e852fe257f10ad4a30ef03b))
    ROM_LOAD("pinnode-LPC1112_101-1_42_0.hex", 0x0705f000, 0x00008784, CRC(ab4924ad) SHA1(5f38e9f39662ba80fb76ace6703c41b33904b00f))
    ROM_LOAD("pinnode-LPC1112_201-1_42_0.hex", 0x07068000, 0x00008784, CRC(7faec96f) SHA1(d5b107365ccc71f2a9d2504af171fbc3c664e573))
    ROM_LOAD("pinnode-LPC1313-1_42_0.hex", 0x07071000, 0x00011a12, CRC(28a3d6d9) SHA1(d53a5312caa6f9770f77869ea4962d98ebcbe2f6))
    ROM_LOAD("tmc2590node-LPC1313-1_42_0.hex", 0x07083000, 0x000092c8, CRC(37db6a46) SHA1(ea7e2e0da9965415f46f0acb18e292d2564700a4))
    ROM_LOAD("tmc5041node-LPC1313-1_42_0.hex", 0x0708d000, 0x0000a950, CRC(3e816fe6) SHA1(807b28a715f99479794705c76aac35728eabcec0))
    ROM_LOAD("ws2812node-LPC1313-1_42_0.hex", 0x07098000, 0x00009e0c, CRC(fd4391e0) SHA1(e98f2d19a166b838d519a466da1d8deacd4e974f))
    ROM_LOAD("ws2812pinnode-LPC1313-1_42_0.hex", 0x070a2000, 0x0000cb29, CRC(b02e745b) SHA1(9864db3b6217357287a481061bafd5af8098622c))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x070af000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x070d0000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x071fc000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x07363000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x07366000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x07383000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x073ee000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x07404000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x0740b000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x07428000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x0743b000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x0743f000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x07452000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x0749e000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x07517000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x07575000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x07668000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x07690000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x076c1000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x076d9000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x076de000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x07716000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x077dc000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x077dd000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x077e1000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(mtlr, 105h, 104h, "Metallica Remastered (Limited Edition 1.05.0)", 2024, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Batman 66 (Stern, 2016) - Premium / Limited Edition
/ System 2.7.0. One code for every model (folder batman; it calls itself BATMAN PRE). Its own
/ cabinet numbers: coins 85 (left), 86 (right), 87 (center), 88 (fourth; Fifth 89, Sixth 91),
/ start 82, tournament 83, the Action Button 79, ticket notch 92, tilt 90, slam 93; the CPU
/ board's 101 on (interlock 124). Two flippers. Six balls. Boards: cabinet (1), Playfield 1 and
/ 2 (8, 9), the turntable (10) and Villain Vision (24, an lcdnode: the TV on the turntable,
/ which holds its own stills and shows them by number).
/ The crane and the turntable are motor channels of node 9: PinMAME's mech 0 (the crane's drive,
/ -1 toward Crane Pos. #1 Home 59, +1 toward #6 Away 54) and 1 (the turntable's, -1 toward
/ Turntable Pos. #1 Home 64, +1 toward #3 Away 66); the table moves them and closes their
/ position switches. Lamps to 218: the playfield's and cabinet's to 150, then the LE/SLE Topper,
/ which the LE and the SLE have (node 13, the program's "LE/SLE Topper (Optional)", fitted since
/ 2026-12-28): Bat Signal 176, Logo 177, Left/Right Beacon 178/179, Mars Lights 180-191, Robin GI
/ 192-197, Batman GI 199-204 and its speaker lights 208-212, 215-218. The Accessory Topper (node
/ 12: Bat Signal 160, Topper GI 167/168, speaker lights 208-219) is not fitted: its LEDs are not
/ lamps. With the topper the LE's NVRAM differs in 14 counter-like bytes; an older .nv still keeps
/ its settings, with no update screen or alert.
/ Villain Vision is PinMAME's display 1, 320x240, its stills from
/ the folder bm66_114h_tv beside the set (<number>.ppm). The program serves every model and calls
/ itself BATMAN PRE; a blank cabinet record gets the LE's model code, I0 (the owner's table is an
/ LE). 5.7 GB in 6599 files, 44 of them ROMs: bm66_114h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT_TV(bm66, "batman", "I0", 218, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 85, 86, 87, 88, 90, 93), SPIKE2_BOARD(13))
ROM_START(bm66_114h)
  ROM_REGION(0x01000000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(ddd76add) SHA1(94d2e37012eec7950a141ef523997963188aefb2))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(72a1754b) SHA1(3ce340878b91406a99f1c2c141fbc05303bd519d))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(d7627a55) SHA1(b1e344a105db4c1f0bf325bd6c7b5996862aaf0d))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(168cbf70) SHA1(671beef922101b8a022bc77e069c808060787111))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(09d2e511) SHA1(56a313e6da13fabe1d960940dbe8a7cd42acb842))
    ROM_LOAD("game", 0x00071000, 0x007cfbd4, CRC(a964b260) SHA1(54431ab07407d283b3e853717c8dbb2dd3b329f3))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00841000, 0x00009e0c, CRC(148c6553) SHA1(d4958e6281b11817065c2bdbe62bc45944ea2deb))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x0084b000, 0x000092c8, CRC(35c67c33) SHA1(e3d28ddbde58a98863b637a69ab6587896544b83))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00855000, 0x0000bfe5, CRC(c7c78f55) SHA1(06fe9ef1d39a5d0ebade43db42d4d2fc9a9b2c21))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00861000, 0x00008784, CRC(5abd0f30) SHA1(c87d3c769f741461c2a1498f59c1cb169eb50fc7))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x0086a000, 0x00009e0c, CRC(f78a586c) SHA1(834f4df3d16a98fddb3f0dd20c8c1986fb93c4a7))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00874000, 0x00008784, CRC(2b87e256) SHA1(2bff5e4d4256b044db418e36fba8122a63aa3b4d))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0087d000, 0x00008784, CRC(770a0185) SHA1(14796a9c156a69506f6c2fc9a0a564590c6952e6))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00886000, 0x00008784, CRC(883ed77b) SHA1(97a5a95c862035cda41de346349bc3344a8722ff))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0088f000, 0x00011a12, CRC(2c06cfe4) SHA1(32b6f57081c4f9afde3c3deb6bcf4bd5e8614669))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x008a1000, 0x000092c8, CRC(f3ec5160) SHA1(328dbed247584b0e0a3ca7814cdbfeb607e120b6))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x008ab000, 0x0000a950, CRC(b4dd8a3c) SHA1(00031468e043c63b1137b54bc56b6b599347ea07))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x008b6000, 0x00009e0c, CRC(6ee2af30) SHA1(932b9b2e19aab66fa68adc8928dd4e1cb5d19fec))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x008c0000, 0x0000cb29, CRC(11efe8c6) SHA1(872a981b5dd991a0ee741d135608bc51087808d1))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x008cd000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x008ee000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00a1a000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00b81000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00b84000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00ba1000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00c0c000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00c22000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00c29000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00c46000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00c59000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00c5d000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00c70000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00cbc000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00d35000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00d93000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00e86000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00eae000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00edf000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00ef7000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00efc000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00f34000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00ffa000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00ffb000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00fff000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(bm66, 114h, "Batman 66 (Limited Edition 1.14.0)", 2016, "Stern", spike2_tv, 0)

/*-------------------------------------------------------------------
/ Batman 66 1.13.0 (BATMAN PRE, as 1.14): 1.14's switches and LEDs (the game's device tables,
/ harness; their names in capitals), boards (1, 8, 9, 10 the turntable's, the TV's lcdnode), motor
/ channels (the crane and the turntable, mechs 0 and 1; set up with one byte fewer), root files and
/ kernel; its own program, conagent, image.bin and 54 LCD scenes, node firmware 1.19 (15 files, so
/ 42 ROMs; 1.14: 1.33, 17 files) and none of 1.14's online-service files (34). Its coils carry no
/ numbers of their own - no table of the manual's, and 0 in the device table - so its 19 coils take
/ 1.14's by name (spike2_coilNumbers; all 19 named alike, on the same outputs): a table made for
/ 1.14 runs it. A game (harness): coins on the coin meter (51), START, GAME ON (33), the trough (1),
/ flippers 3/4, slings 5/6, as 1.14; the shaker motor only on its own (7). Villain Vision's stills
/ from the folder bm66_113h_tv beside the set. 5.7 GB in 6563 files, 42 of them ROMs: bm66_113h/
/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
ROM_START(bm66_113h)
  ROM_REGION(0x00f35000, REGION_USER1, 0)
    ROM_LOAD("coil4node-LPC1112_101-1_19_0.hex", 0x00000000, 0x00008784, CRC(c90d12c7) SHA1(a941cf26c8e9160d0acbed6a254e8f00227a56aa))
    ROM_LOAD("coil4node-LPC1112_201-1_19_0.hex", 0x00009000, 0x00008784, CRC(dbb1e1d6) SHA1(7c2530ea71e4dbc573a118e4d692be8348f5a64b))
    ROM_LOAD("coil4node-LPC1313-1_19_0.hex", 0x00012000, 0x0000f839, CRC(3bf70527) SHA1(4a427cf8f266bd7f57de523aa18ee7b89e130649))
    ROM_LOAD("conagent", 0x00022000, 0x0003ccac, CRC(94187ea9) SHA1(44145d4cb01e5db61f8c9eec3ee607609637543c))
    ROM_LOAD("game", 0x0005f000, 0x007242bc, CRC(e39920aa) SHA1(4e11096f5e2d4ad24a5eb0fc9bee4722b2a06908))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_19_0.hex", 0x00784000, 0x00009e0c, CRC(ed35870c) SHA1(23c91399c9c996fad6e3683c3cc2ab0e2da66cfc))
    ROM_LOAD("hdminode-LPC1313-1_19_0.hex", 0x0078e000, 0x0000b494, CRC(0e8734dc) SHA1(cd17df48ad2f5297c44701b3e0e12ab7f6eada99))
    ROM_LOAD("lcdnode-LPC1113_302-1_19_0.hex", 0x0079a000, 0x0000bfe5, CRC(40378a35) SHA1(966f7ac11fcb36e8b79a6a3c1b38af93a623a2eb))
    ROM_LOAD("magsensornode-LPC812-1_19_0.hex", 0x007a6000, 0x00008784, CRC(166d1039) SHA1(6e2cd2bba839590f18356b662b66ff21130446a0))
    ROM_LOAD("node4-LPC1124_303-1_19_0.hex", 0x007af000, 0x00009e0c, CRC(bfbc31a0) SHA1(6a5ea037fe847aa0a2740ce6e745a51d5b1bacd3))
    ROM_LOAD("node4-LPC812-1_19_0.hex", 0x007b9000, 0x00008784, CRC(28564b94) SHA1(02e9b32270fb407921c8d402b5f90fae0585a1be))
    ROM_LOAD("pinnode-LPC1112_101-1_19_0.hex", 0x007c2000, 0x00008784, CRC(9a2a83f3) SHA1(d8ebf7923b7722bdcd59aa62bebf5e89baba5ce9))
    ROM_LOAD("pinnode-LPC1112_201-1_19_0.hex", 0x007cb000, 0x00008784, CRC(0c3462f7) SHA1(6038941f9b377f0486d7a96584773317ac635008))
    ROM_LOAD("pinnode-LPC1313-1_19_0.hex", 0x007d4000, 0x0001037d, CRC(2d36df1d) SHA1(51ed0b45c29fade1c6e416a2a76b75a38d6b0faf))
    ROM_LOAD("tmc2590node-LPC1313-1_19_0.hex", 0x007e5000, 0x00008784, CRC(ddff7259) SHA1(0ac448a5fc8b9a9723551e662977f84b1b4c5e6b))
    ROM_LOAD("tmc5041node-LPC1313-1_19_0.hex", 0x007ee000, 0x00009e0c, CRC(bc08283f) SHA1(d78ca5ed2c04133d85468b4e801b3a61d66efbfa))
    ROM_LOAD("ws2812node-LPC1313-1_19_0.hex", 0x007f8000, 0x00009e0c, CRC(e504838b) SHA1(2b24d55c2837cf36192b8ec4c909484b40b8d15a))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00802000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00823000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x0094f000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00ab6000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00ab9000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00ad6000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00b41000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00b57000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00b5e000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00b7b000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00b8e000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00b92000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00ba5000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00bf1000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00c6a000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00cc8000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00dbb000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00de3000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00e14000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00e2c000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00e31000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00e69000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00f2f000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00f30000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00f34000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(bm66, 113h, 114h, "Batman 66 (Limited Edition 1.13.0)", 2016, "Stern", spike2_tv, 0)

/*-------------------------------------------------------------------
/ Batman 66 (Stern, 2016) - Super Limited Edition, 1.14.0
/ The LE's card, files and machine (the SLE manual's boards, switches, coils and lamps are the
/ LE's, with the LE/SLE Topper, node 13): only the cabinet's records differ. A blank cabinet record
/ gets the SLE's model code, I3, so the program calls itself BATMAN SLE; a blank edition record a
/ unit (spike2_devices: provision_edition_record), so its SLE speech, a first name the adjustment
/ SLE Custom Speech picks, can play.
/ Its ROM list is 1.14.0's, so it plays from bm66_114h's files (spike2_find_set) and Villain
/ Vision's stills of bm66_114h_tv; a bm66_114s/ folder or zip of its own goes first. Its NVRAM
/ is its own (bm66_114s.nv): the LE's keeps the LE's record
/-------------------------------------------------------------------*/
SPIKE2_INIT_TV(bm66_114s, "batman", "I3", 218, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 85, 86, 87, 88, 90, 93), SPIKE2_BOARD(13))
#define rom_bm66_114s rom_bm66_114h
CORE_CLONEDEFNV(bm66_114s, bm66_114h, "Batman 66 (Super Limited Edition 1.14.0)", 2016, "Stern", spike2_tv, 0)

/*-------------------------------------------------------------------
/ Avengers: Infinity Quest (Stern, 2020) - Premium / Limited Edition
/ System 2.7.0. One code for the Premium and the LE (folder avengers_infinity_le). The cabinet
/ numbered as Godzilla's: coins 76-79 (fifth 80, sixth 82), start 73, tournament 74, the Action
/ Button 70, ticket notch 83, tilt 81, slam 84; the CPU board's 101 on (interlock 125). An upper
/ left flipper on its own button leaf (13, EOS 23; coil 8). Six balls. Boards: cabinet (1),
/ Lower and Upper Playfield (8, 9); no motor channels or steppers. Doctor Strange's disc turns
/ freely and a magnetic angle sensor on node 8 reads it: a table sets the angle's ten bits on
/ switches 88-97 (a closed switch a 1) and the board raises 99 itself (as Bond's wheel). The
/ Strange Motor (coil 14, a plain driver) cranks the disc up and down between Disc Scoop Down
/ (87) and Up (86), opening the portal into the subway. Lamps to 215 and the topper's (node 12,
/ optional, fitted) 220-249; with it the game collects topper gems for a Gem Mania. 1.8 GB in 2249 files, 44 of them ROMs: aiq_110h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(aiq, "avengers_infinity_le", 249, FLIP_L | FLIP_UL, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 0, 23, 0, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(12))
ROM_START(aiq_110h)
  ROM_REGION(0x00f3a000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(a215fefc) SHA1(8b97d3f2c785f8e76df14029b7b146e11cd9fc1b))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(6597909a) SHA1(93ce430a08c9d6d24b1e41f34765290cc07d5789))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(7762cde7) SHA1(1dadc36d5c6c84d6737f431ff568764f5e56835e))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(c4ca98ee) SHA1(985764760faa0d7df5f4b118678e1cd96325d4c9))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(eff21893) SHA1(e1043fb668a88b807afc2d42e29add771ad891fd))
    ROM_LOAD("game", 0x00071000, 0x00709128, CRC(df4d9bad) SHA1(ef9ee30948069d1accc67d205c377b3e5d2565c2))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x0077b000, 0x00009e0c, CRC(6aa1a00b) SHA1(d7c3ab944933acfb926bbae4df194c2f6dd17c9d))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00785000, 0x000092c8, CRC(0231a3ce) SHA1(efc73a595ae8820ae8084f149cb7859075da93e9))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x0078f000, 0x0000bfe5, CRC(7b77fb68) SHA1(99227d5fafca81cc04d8cd19f6cf3febd09d153e))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x0079b000, 0x00008784, CRC(ec105ed4) SHA1(40ca4aafb61acea5ece020100bf9800a8eaa79d7))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x007a4000, 0x00009e0c, CRC(b3470755) SHA1(e8e49bac3c1ec8cc0baf5733e9bc7a7cb8ce3e92))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x007ae000, 0x00008784, CRC(b397b46f) SHA1(2fbe19974ce787c78d567f808c44d4f0f7bd4a95))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x007b7000, 0x00008784, CRC(5c823f3e) SHA1(721af20e2b038447c2a48f060a4b95c0e4194f3b))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x007c0000, 0x00008784, CRC(dd2fa2fb) SHA1(865fe3657cdf67aa98e4e56e6221d1450b3861ec))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x007c9000, 0x00011a12, CRC(f98b3955) SHA1(60566a1b6cdf92324175b6d11bf8acbc6cd26418))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x007db000, 0x000092c8, CRC(c84afb4c) SHA1(2116295c7bcf199b6fceac5d20696ec3540a53bc))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x007e5000, 0x0000a950, CRC(c825e14c) SHA1(653bfaf2cac5dc745a665aedb242d41e92ed2f79))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x007f0000, 0x00009e0c, CRC(cceb1076) SHA1(eb75ae769a68b1ff54fd971715f40c60a7a9e500))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x007fa000, 0x0000cb29, CRC(fb61471c) SHA1(5ee9a49d901d8de813a23ac5ee1c424c1979b39c))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00807000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00828000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00954000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00abb000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00abe000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00adb000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00b46000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00b5c000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00b63000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00b80000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00b93000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00b97000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00baa000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00bf6000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00c6f000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00ccd000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00dc0000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00de8000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00e19000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00e31000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00e36000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00e6e000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00f34000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00f35000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00f39000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(aiq, 110h, "Avengers: Infinity Quest (Limited Edition 1.10.0)", 2020, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Avengers: Infinity Quest 1.12.0: 1.10's switches, coils and LEDs (the game's device tables,
/ harness), boards (1, 8, 9) and root files, system 2.7.0; its own program and conagent; node
/ firmware 1.42. 1.8 GB in 2250 files, 44 of them ROMs: aiq_112h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
ROM_START(aiq_112h)
  ROM_REGION(0x00f07000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_42_0.hex", 0x00000000, 0x00010ec1, CRC(57c919bc) SHA1(6eb866ddf37afca6b85e1375f445fac3ece6ed81))
    ROM_LOAD("coil4node-LPC1112_101-1_42_0.hex", 0x00011000, 0x00008784, CRC(a4768209) SHA1(1a62574cbe686601ae27d063e5cfefe09d2f8f31))
    ROM_LOAD("coil4node-LPC1112_201-1_42_0.hex", 0x0001a000, 0x00008784, CRC(28bd361c) SHA1(ae56ca0ec28e76e767f46005f9a0606dac3a1534))
    ROM_LOAD("coil4node-LPC1313-1_42_0.hex", 0x00023000, 0x00010ec1, CRC(27484aa6) SHA1(cfb06060e27f884a630f47ff3137b42620b9a263))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(448fde76) SHA1(e2f6a2f44766cd9b7ef91d0631eaf1a8190b4ca6))
    ROM_LOAD("game", 0x00071000, 0x006d6a08, CRC(18257afd) SHA1(86358bd607f08d12f1ef1a863a737f0871785c8e))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_42_0.hex", 0x00748000, 0x00009e0c, CRC(cbfa9b7d) SHA1(160e695fe0448fd55745ea74c8bff5a99baf80fd))
    ROM_LOAD("hdminode-LPC1313-1_42_0.hex", 0x00752000, 0x000092c8, CRC(2d2c8128) SHA1(700b64a95054b3841b6d676842c69108f5db881c))
    ROM_LOAD("lcdnode-LPC1113_302-1_42_0.hex", 0x0075c000, 0x0000bfe5, CRC(9ec17927) SHA1(3bdf605e9fcacec3833e165f4d9bcad0eecf910f))
    ROM_LOAD("magsensornode-LPC812-1_42_0.hex", 0x00768000, 0x00008784, CRC(e099689a) SHA1(13b32f5171bf07310e3391f35e928589e972a608))
    ROM_LOAD("node4-LPC1124_303-1_42_0.hex", 0x00771000, 0x00009e0c, CRC(64228600) SHA1(ae990f7748f4ff8aee68eff80c64283d612b6b68))
    ROM_LOAD("node4-LPC812-1_42_0.hex", 0x0077b000, 0x00008784, CRC(d7326dbc) SHA1(a6d62408caff4a075cdcdd6173af97eacba7777c))
    ROM_LOAD("pinnode-LPC1112_101-1_42_0.hex", 0x00784000, 0x00008784, CRC(07fbad3a) SHA1(d68ae5c2e4178132d30eb32ad9b8f2fee602eca7))
    ROM_LOAD("pinnode-LPC1112_201-1_42_0.hex", 0x0078d000, 0x00008784, CRC(e0b3d627) SHA1(b8111168ac739993f516b98e3f7e29ee8efe621c))
    ROM_LOAD("pinnode-LPC1313-1_42_0.hex", 0x00796000, 0x00011a12, CRC(4abb4342) SHA1(a00f8b53c291a3c006a5ec4814df1249ebff0083))
    ROM_LOAD("tmc2590node-LPC1313-1_42_0.hex", 0x007a8000, 0x000092c8, CRC(05d346cd) SHA1(2c7ee317fd3b23776552943ee823e0f86fd0a0fa))
    ROM_LOAD("tmc5041node-LPC1313-1_42_0.hex", 0x007b2000, 0x0000a950, CRC(95cdd605) SHA1(760ce56773ac946503f5ea0422c25a3f3af19dfd))
    ROM_LOAD("ws2812node-LPC1313-1_42_0.hex", 0x007bd000, 0x00009e0c, CRC(38186036) SHA1(a1cf886d4e9c2f8aad32a1fbcd51a09e22b1dfb0))
    ROM_LOAD("ws2812pinnode-LPC1313-1_42_0.hex", 0x007c7000, 0x0000cb29, CRC(1d062a1d) SHA1(e9fbc6d8dc9a451ac2476460ac84e494758c1481))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x007d4000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x007f5000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00921000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00a88000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00a8b000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00aa8000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00b13000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00b29000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00b30000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00b4d000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00b60000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00b64000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00b77000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00bc3000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00c3c000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00c9a000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00d8d000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00db5000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00de6000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00dfe000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00e03000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00e3b000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00f01000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00f02000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00f06000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(aiq, 112h, 110h, "Avengers: Infinity Quest (Limited Edition 1.12.0)", 2020, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Avengers: Infinity Quest (Stern, 2020) - Pro
/ Its own program and conagent (folder avengers_infinity_pro; it calls itself AVENGERS: INFINITY
/ QUEST PRO and has the alert "PRE/LE CODE PRESENT ON PRO GAME"); the other 42 ROMs (node firmware
/ 1.42), the root files and the kernel are the LE 1.12.0's. The LE's cabinet numbers, upper left
/ flipper (13, EOS 23; coil 8), tower (magnet 13, Up Post Left 12), Doctor Strange's disc on node
/ 8's angle sensor (88-99) and lamps to 215, without the subway (Subway Lock 16, Subway VUK 9; optos
/ 46-49), the Strange Motor (14) and Disc Scoop Up and Down (86, 87), the Loop Ramp Exit (32) and
/ eight LEDs (Center and Right Subway, Glove Spotlight, Disc Flash). Switch 33 is the Antman Target,
/ 60 the Captive Ball Rollover, 61 the Right Spinner. 103 switches, 18 coils, 176 LED channels,
/ boards 1, 8, 9 and the topper (12: 220-249, as the LE's). The set is named as upstream's are: a
/ Limited Edition with h (aiq_112h), the Pro
/ without. 1.8 GB in 2250 files, 44 of them ROMs: aiq_112/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(aiq_112, "avengers_infinity_pro", 249, FLIP_L | FLIP_UL, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 0, 23, 0, 76, 77, 78, 79, 81, 84), SPIKE2_BOARD(12))
ROM_START(aiq_112)
  ROM_REGION(0x00ef8000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_42_0.hex", 0x00000000, 0x00010ec1, CRC(57c919bc) SHA1(6eb866ddf37afca6b85e1375f445fac3ece6ed81))
    ROM_LOAD("coil4node-LPC1112_101-1_42_0.hex", 0x00011000, 0x00008784, CRC(a4768209) SHA1(1a62574cbe686601ae27d063e5cfefe09d2f8f31))
    ROM_LOAD("coil4node-LPC1112_201-1_42_0.hex", 0x0001a000, 0x00008784, CRC(28bd361c) SHA1(ae56ca0ec28e76e767f46005f9a0606dac3a1534))
    ROM_LOAD("coil4node-LPC1313-1_42_0.hex", 0x00023000, 0x00010ec1, CRC(27484aa6) SHA1(cfb06060e27f884a630f47ff3137b42620b9a263))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(45b21992) SHA1(dcc25edfdd31407af1ffa0c607bec4262746bf33))
    ROM_LOAD("game", 0x00071000, 0x006c72b8, CRC(567c53d9) SHA1(20bbea5f9615c5944022d3b9dec2de7621deb996))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_42_0.hex", 0x00739000, 0x00009e0c, CRC(cbfa9b7d) SHA1(160e695fe0448fd55745ea74c8bff5a99baf80fd))
    ROM_LOAD("hdminode-LPC1313-1_42_0.hex", 0x00743000, 0x000092c8, CRC(2d2c8128) SHA1(700b64a95054b3841b6d676842c69108f5db881c))
    ROM_LOAD("lcdnode-LPC1113_302-1_42_0.hex", 0x0074d000, 0x0000bfe5, CRC(9ec17927) SHA1(3bdf605e9fcacec3833e165f4d9bcad0eecf910f))
    ROM_LOAD("magsensornode-LPC812-1_42_0.hex", 0x00759000, 0x00008784, CRC(e099689a) SHA1(13b32f5171bf07310e3391f35e928589e972a608))
    ROM_LOAD("node4-LPC1124_303-1_42_0.hex", 0x00762000, 0x00009e0c, CRC(64228600) SHA1(ae990f7748f4ff8aee68eff80c64283d612b6b68))
    ROM_LOAD("node4-LPC812-1_42_0.hex", 0x0076c000, 0x00008784, CRC(d7326dbc) SHA1(a6d62408caff4a075cdcdd6173af97eacba7777c))
    ROM_LOAD("pinnode-LPC1112_101-1_42_0.hex", 0x00775000, 0x00008784, CRC(07fbad3a) SHA1(d68ae5c2e4178132d30eb32ad9b8f2fee602eca7))
    ROM_LOAD("pinnode-LPC1112_201-1_42_0.hex", 0x0077e000, 0x00008784, CRC(e0b3d627) SHA1(b8111168ac739993f516b98e3f7e29ee8efe621c))
    ROM_LOAD("pinnode-LPC1313-1_42_0.hex", 0x00787000, 0x00011a12, CRC(4abb4342) SHA1(a00f8b53c291a3c006a5ec4814df1249ebff0083))
    ROM_LOAD("tmc2590node-LPC1313-1_42_0.hex", 0x00799000, 0x000092c8, CRC(05d346cd) SHA1(2c7ee317fd3b23776552943ee823e0f86fd0a0fa))
    ROM_LOAD("tmc5041node-LPC1313-1_42_0.hex", 0x007a3000, 0x0000a950, CRC(95cdd605) SHA1(760ce56773ac946503f5ea0422c25a3f3af19dfd))
    ROM_LOAD("ws2812node-LPC1313-1_42_0.hex", 0x007ae000, 0x00009e0c, CRC(38186036) SHA1(a1cf886d4e9c2f8aad32a1fbcd51a09e22b1dfb0))
    ROM_LOAD("ws2812pinnode-LPC1313-1_42_0.hex", 0x007b8000, 0x0000cb29, CRC(1d062a1d) SHA1(e9fbc6d8dc9a451ac2476460ac84e494758c1481))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x007c5000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x007e6000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00912000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00a79000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00a7c000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00a99000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00b04000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00b1a000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00b21000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00b3e000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00b51000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00b55000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00b68000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00bb4000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00c2d000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00c8b000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00d7e000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00da6000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00dd7000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00def000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00df4000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00e2c000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00ef2000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00ef3000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00ef7000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(aiq_112, "Avengers: Infinity Quest (Pro 1.12.0)", 2020, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ John Wick (Stern, 2024) - Premium / Limited Edition
/ System 2.7.0. One code for the Premium and the LE (folder john_wick_le; it calls itself JOHN
/ WICK PRE/LE). Numbered as The Munsters: coins 96-99 (fifth 100, sixth 102), start 93,
/ tournament 94, the Lockdown Button 90, ticket notch 103, tilt 101, slam 104; the CPU board's
/ 1001-1024. Two flippers. Six balls.
/ Boards: cabinet (1), Playfield 1 and 2 (8, 9). The car is a motor the game drives line by line,
/ as LED channels of the playfield's pinnode (node 9) to its Serial Motor Driver board: Car Motor
/ Enable, Control 1A and 2A, numbered as lamps 588-590 (as Star Wars' fork ramp motor), between
/ Car Motor Home (45) and Away (44), the table's to close. Lamps to 181 on the game's own boards, the
/ backbox speaker lights 220-288 (node 7) and the cabinet's expression lighting 300-587 (node 2), both
/ optional boards fitted here, as is the topper: lamps 600-866 (node 12) and an hourglass on a stepper
/ board (node 13: mech 1, steps within its turn of 200; its opto 241 is the library's).
/ 7.7 GB in 1036 files, 44 of them ROMs: jw_102h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(jw, "john_wick_le", 866, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(2) | SPIKE2_BOARD(7) | SPIKE2_BOARD(12) | SPIKE2_BOARD(13))
ROM_START(jw_102h)
  ROM_REGION(0x00eb0000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(92c348e3) SHA1(5bc0a7362fcd974e8f2d2dc797d6ca0bfeb4f3b8))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(1375845a) SHA1(f0319ccde8b3995ce9194e2a89e5b4dfb229af01))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(dcff5354) SHA1(74dfe3bee630b7f0f5d21bce9d31f635b2f1445d))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(ba13b484) SHA1(8f0a802e0ee3c8dc29ac0bdb48f411581e8ea834))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(9fb7c359) SHA1(9831ba4793ec1c51f7374c964d91f1f4da04fe26))
    ROM_LOAD("game", 0x00071000, 0x0067f60c, CRC(72c2ac12) SHA1(f56bee636e6a2ca74ccae407c54a43fb0b7a3707))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x006f1000, 0x00009e0c, CRC(53852b04) SHA1(bf6853db120190c0dfe11b1f523ddca66709cce4))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x006fb000, 0x000092c8, CRC(33e62439) SHA1(32db5d9bed024c59d1e29bf751918446709ea2b7))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00705000, 0x0000bfe5, CRC(8e3d7fd3) SHA1(f5bad6e096138169069fa2186cb674aa8c10e5ce))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00711000, 0x00008784, CRC(709fbab2) SHA1(4cef467a3c2fd5beae53dabe8e0b934f8a049ff1))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x0071a000, 0x00009e0c, CRC(8c567552) SHA1(95cdcc3e7e6b18f3231209e69556e094e4aad239))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00724000, 0x00008784, CRC(3f183a1e) SHA1(815a16eb58b54a2be7037513beee89145deb6a27))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0072d000, 0x00008784, CRC(381834cf) SHA1(26dee828b88f18d77fe8b5d4d0083162089165eb))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00736000, 0x00008784, CRC(37a44380) SHA1(8ad932c5da6a41e8410e589e7248f9bb08c300d8))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0073f000, 0x00011a12, CRC(5b4345cf) SHA1(1f2076352fc822c745699f41767a86d1bad2cf18))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x00751000, 0x000092c8, CRC(0ed4b481) SHA1(0077eaa94227256801d1ade612fb15281428b842))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0075b000, 0x0000a950, CRC(26ae75ca) SHA1(9db11e4235e8fd3be28c00a202aca8cdfd0fc8b9))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00766000, 0x00009e0c, CRC(e61d2b57) SHA1(b5956180f52e344ad6c2d4e384abeb178a33669e))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x00770000, 0x0000cb29, CRC(13e1e9ad) SHA1(4038d38fd1c901d3d28784daa920ea122f55725e))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0077d000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0079e000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x008ca000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00a31000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00a34000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00a51000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00abc000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00ad2000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00ad9000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00af6000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00b09000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00b0d000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00b20000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00b6c000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00be5000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00c43000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00d36000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00d5e000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00d8f000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00da7000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00dac000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00de4000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00eaa000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00eab000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00eaf000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(jw, 102h, "John Wick (Limited Edition 1.02.0)", 2024, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ John Wick (Stern, 2024) - Pro
/ Its own program and conagent (folder john_wick_pro; it calls itself JOHN WICK PRO and has the
/ alert "PRE/LE CODE PRESENT ON PRO GAME"), its image files (image.bin, image-sc01 to sc14) and 49
/ LCD scenes; the other 42 ROMs, the root files and the kernel are the LE 1.02.0's. The LE's cabinet
/ numbers (coins 96-99, start 93, the Lockdown Button 90, tilt 101, slam 104; the CPU board's
/ 1001-1024) and two flippers, without the moving car (no Car Motor Enable or Control 1A/2A,
/ 588-590, no Car Motor Home/Away, 45, 44, no Car Front or Hold Opto, 40, 41: no mechs) - a car bash
/ coil instead (Car, 13; 42 is the Car Hit Opto) - and without the crate (8), the marker (9), the
/ dance floor drop target (14, 15; its opto 69), the diverter (19), the lock post and its lock (20;
/ 54-56) and the Lower Left Spotlight (160). 15 coils, 97 switches, 761 LED channels, lamps to 181
/ and the LE's speaker and cabinet lights and topper (the hourglass mech 0 here), boards 1, 4, 8, 9
/ (and 2, 7, 12 and 13). The set is named as
/ upstream's are: a Limited Edition with h (jw_102h), the Pro without. 7.7 GB in 1036 files, 44 of
/ them ROMs: jw_102/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(jw_102, "john_wick_pro", 866, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(2) | SPIKE2_BOARD(7) | SPIKE2_BOARD(12) | SPIKE2_BOARD(13))
ROM_START(jw_102)
  ROM_REGION(0x00e9c000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(92c348e3) SHA1(5bc0a7362fcd974e8f2d2dc797d6ca0bfeb4f3b8))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(1375845a) SHA1(f0319ccde8b3995ce9194e2a89e5b4dfb229af01))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(dcff5354) SHA1(74dfe3bee630b7f0f5d21bce9d31f635b2f1445d))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(ba13b484) SHA1(8f0a802e0ee3c8dc29ac0bdb48f411581e8ea834))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(0f017668) SHA1(36d6bd1026f4dc2068e7cb30728c4173e65d420d))
    ROM_LOAD("game", 0x00071000, 0x0066b780, CRC(b525c1c7) SHA1(175217c7cca59aa868fbe6c5ce7c1b0b618b916b))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x006dd000, 0x00009e0c, CRC(53852b04) SHA1(bf6853db120190c0dfe11b1f523ddca66709cce4))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x006e7000, 0x000092c8, CRC(33e62439) SHA1(32db5d9bed024c59d1e29bf751918446709ea2b7))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x006f1000, 0x0000bfe5, CRC(8e3d7fd3) SHA1(f5bad6e096138169069fa2186cb674aa8c10e5ce))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x006fd000, 0x00008784, CRC(709fbab2) SHA1(4cef467a3c2fd5beae53dabe8e0b934f8a049ff1))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x00706000, 0x00009e0c, CRC(8c567552) SHA1(95cdcc3e7e6b18f3231209e69556e094e4aad239))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00710000, 0x00008784, CRC(3f183a1e) SHA1(815a16eb58b54a2be7037513beee89145deb6a27))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x00719000, 0x00008784, CRC(381834cf) SHA1(26dee828b88f18d77fe8b5d4d0083162089165eb))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00722000, 0x00008784, CRC(37a44380) SHA1(8ad932c5da6a41e8410e589e7248f9bb08c300d8))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0072b000, 0x00011a12, CRC(5b4345cf) SHA1(1f2076352fc822c745699f41767a86d1bad2cf18))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x0073d000, 0x000092c8, CRC(0ed4b481) SHA1(0077eaa94227256801d1ade612fb15281428b842))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x00747000, 0x0000a950, CRC(26ae75ca) SHA1(9db11e4235e8fd3be28c00a202aca8cdfd0fc8b9))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00752000, 0x00009e0c, CRC(e61d2b57) SHA1(b5956180f52e344ad6c2d4e384abeb178a33669e))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x0075c000, 0x0000cb29, CRC(13e1e9ad) SHA1(4038d38fd1c901d3d28784daa920ea122f55725e))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00769000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0078a000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x008b6000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00a1d000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00a20000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00a3d000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00aa8000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00abe000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00ac5000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00ae2000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00af5000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00af9000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00b0c000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00b58000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00bd1000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00c2f000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00d22000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00d4a000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00d7b000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d93000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d98000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00dd0000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e96000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e97000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e9b000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(jw_102, "John Wick (Pro 1.02.0)", 2024, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Black Knight: Sword of Rage (Stern, 2019) - Premium / Limited Edition
/ One code for the Premium and the LE (folder sword_of_rage_le; it calls itself BLACK KNIGHT SWORD
/ OF RAGE LE, PRE/LE, and stops on a Pro: "PRE/LE CODE PRESENT ON PRO GAME"). Numbered as Foo
/ Fighters but its slam tilt: coins 106 (left), 107 (right), 108 (center), 109 (fourth; Fifth 110,
/ Sixth 112), start 103, tournament 104, the Lockdown Button 100, tilt 111, slam 113, ticket notch
/ 114; the CPU board's 1001-1020, interlock 1025 (not 1024). An upper right flipper on the right
/ button's second leaf (14, EOS 24; coil 9), on the upper playfield. Six balls. Boards: cabinet (1),
/ Playfield 1 and 2 (8, 9), and the topper (12), optional but fitted: a knight's head on two hobby
/ servos, Up/Down (36, PinMAME's 54) and Left/Right (37, its 55), whose levels are the head's place,
/ and lights 200-215 (README.md); the QR scanner (4) is optional. The flail is node 9's motor 0, on
/ the board's own LED lines (Flail Motor A0 / A1, Motor Reference 1 and 2) and counted on Flail Motor
/ Opto 1 and 2 (53, 54): set up with no position inputs and sent to a count (75 at power-on) -
/ PinMAME's mech 0, that count. Lamps to 178, the topper's to 215.
/ 2.4 GB in 383 files, 44 of them ROMs: bksor_119h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(bksor, "sword_of_rage_le", 215, FLIP_L | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 14, 0, 24, 106, 107, 108, 109, 111, 113), SPIKE2_BOARD(12))
ROM_START(bksor_119h)
  ROM_REGION(0x00e46000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(75296570) SHA1(2ea3b1efe92259fd5991dced30593d4e52f5fca5))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(6f476951) SHA1(c0893f833ca8c933d4f4a01a1f839cf1c5476830))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(457e0c5b) SHA1(7921a1dc8a9e4018e18b6d308758c1808d50e054))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(fdfbfee3) SHA1(87551a1021f3530435309616295d9519886f7ee5))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(9c6ecd02) SHA1(83a8eadc857cc1a8b3660e59a9ee86560c1efbbb))
    ROM_LOAD("game", 0x00071000, 0x0061579c, CRC(7e29df31) SHA1(579d8e921966e7e31fbc29acedd3470c0773a86e))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00687000, 0x00009e0c, CRC(dfe9e9f9) SHA1(a4695349142f75dacaf1c8928d7df45e5c6cbbe1))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00691000, 0x000092c8, CRC(d031e7c6) SHA1(121a05fbaf15ab97bf6ad8d3cd1c41537b55323d))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x0069b000, 0x0000bfe5, CRC(f3162e41) SHA1(9cec0b1dab076d60be09c4cbbfca5054c7e1a2ad))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x006a7000, 0x00008784, CRC(b1bbfb0a) SHA1(bbc5a3a228d957e09300fbd56f7db68fdcdfb4ea))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x006b0000, 0x00009e0c, CRC(18ed9532) SHA1(dc8c7fd03c6360dd28dfcdc6e18a9f1a777a673a))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x006ba000, 0x00008784, CRC(ea892628) SHA1(6df15cc5e5e3eaef471aaf7ba02405d8fcffabc9))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x006c3000, 0x00008784, CRC(2f9b0f7a) SHA1(884ef510906588a43caeb3075327501007054a7e))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x006cc000, 0x00008784, CRC(b5d21130) SHA1(f2ad1d9903d07a4c7ed108c4e9a774fd7415ee62))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x006d5000, 0x00011a12, CRC(047a18ba) SHA1(0ce7ee4a3fb31b74b34c8ddbda169823bc72ad91))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x006e7000, 0x000092c8, CRC(70b7d9dc) SHA1(d55b161b95b907dbaf4e39165de0b92113e81396))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x006f1000, 0x0000a950, CRC(1e889c46) SHA1(83fc8a6650dda96f862d99fdb865abff87d9779c))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x006fc000, 0x00009e0c, CRC(c052ec7d) SHA1(e7ece71ec014dd300e006a5184b5ac2ed1972617))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x00706000, 0x0000cb29, CRC(9e7d37e0) SHA1(bf0efa245805c9d56b2ad8d1c277ea3ca640af6c))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00713000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00734000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00860000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x009c7000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x009ca000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x009e7000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00a52000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00a68000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00a6f000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00a8c000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00a9f000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00aa3000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00ab6000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00b02000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00b7b000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00bd9000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00ccc000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00cf4000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00d25000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d3d000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d42000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00d7a000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e40000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e41000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e45000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(bksor, 119h, "Black Knight: Sword of Rage (Limited Edition 1.19.0)", 2019, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Black Knight: Sword of Rage (Stern, 2019) - Pro
/ Its own program, conagent, image.bin and 14 LCD scenes (folder sword_of_rage_pro; it calls itself
/ BLACK KNIGHT SWORD OF RAGE PRO and stops on a Premium or LE: "PRO CODE PRESENT ON PRE/LE GAME");
/ the other 42 ROMs, the root files and the kernel are the LE's. The LE's cabinet numbers (slam 113,
/ interlock 1025) without the upper playfield - no upper flipper (button 14, EOS 24, coil 9), no U/P
/ lock (coil 17, switches 80-85) - and without the left 1-bank drop (41, coil 16) and the inline drop
/ reset switch (42); a Castle Spinner (44) instead, its flash on the channel of the LE's Shield VUK
/ Flash (166). No flail flashers (174-178), floods (140-145) or lock lamps (131-133). The flail as on
/ the LE: node 9's motor 0, mech 0 its count. Boards as the LE's, the topper (12) fitted. Six balls.
/ 21 coils, 89 switches, 134 LED channels, lamps to 172, the topper's to 215. The set is named as
/ upstream's are: a Limited Edition with h (bksor_119h), the Pro without. 2.4 GB in 383 files, 44 of
/ them ROMs: bksor_119/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(bksor_119, "sword_of_rage_pro", 215, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 106, 107, 108, 109, 111, 113), SPIKE2_BOARD(12))
ROM_START(bksor_119)
  ROM_REGION(0x00e41000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(75296570) SHA1(2ea3b1efe92259fd5991dced30593d4e52f5fca5))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(6f476951) SHA1(c0893f833ca8c933d4f4a01a1f839cf1c5476830))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(457e0c5b) SHA1(7921a1dc8a9e4018e18b6d308758c1808d50e054))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(fdfbfee3) SHA1(87551a1021f3530435309616295d9519886f7ee5))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(ab304415) SHA1(40c2dacfb8c39acdcc6da194e1e7b552ebb4e2aa))
    ROM_LOAD("game", 0x00071000, 0x00610388, CRC(6f41aa58) SHA1(e06259e636e9cf94151064274afbf7f36d0c250d))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00682000, 0x00009e0c, CRC(dfe9e9f9) SHA1(a4695349142f75dacaf1c8928d7df45e5c6cbbe1))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x0068c000, 0x000092c8, CRC(d031e7c6) SHA1(121a05fbaf15ab97bf6ad8d3cd1c41537b55323d))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00696000, 0x0000bfe5, CRC(f3162e41) SHA1(9cec0b1dab076d60be09c4cbbfca5054c7e1a2ad))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x006a2000, 0x00008784, CRC(b1bbfb0a) SHA1(bbc5a3a228d957e09300fbd56f7db68fdcdfb4ea))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x006ab000, 0x00009e0c, CRC(18ed9532) SHA1(dc8c7fd03c6360dd28dfcdc6e18a9f1a777a673a))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x006b5000, 0x00008784, CRC(ea892628) SHA1(6df15cc5e5e3eaef471aaf7ba02405d8fcffabc9))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x006be000, 0x00008784, CRC(2f9b0f7a) SHA1(884ef510906588a43caeb3075327501007054a7e))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x006c7000, 0x00008784, CRC(b5d21130) SHA1(f2ad1d9903d07a4c7ed108c4e9a774fd7415ee62))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x006d0000, 0x00011a12, CRC(047a18ba) SHA1(0ce7ee4a3fb31b74b34c8ddbda169823bc72ad91))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x006e2000, 0x000092c8, CRC(70b7d9dc) SHA1(d55b161b95b907dbaf4e39165de0b92113e81396))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x006ec000, 0x0000a950, CRC(1e889c46) SHA1(83fc8a6650dda96f862d99fdb865abff87d9779c))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x006f7000, 0x00009e0c, CRC(c052ec7d) SHA1(e7ece71ec014dd300e006a5184b5ac2ed1972617))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x00701000, 0x0000cb29, CRC(9e7d37e0) SHA1(bf0efa245805c9d56b2ad8d1c277ea3ca640af6c))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0070e000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0072f000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x0085b000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x009c2000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x009c5000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x009e2000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00a4d000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00a63000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00a6a000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00a87000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00a9a000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00a9e000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00ab1000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00afd000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00b76000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00bd4000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00cc7000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00cef000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00d20000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d38000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d3d000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00d75000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e3b000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e3c000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e40000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(bksor_119, "Black Knight: Sword of Rage (Pro 1.19.0)", 2019, "Stern", spike2, 0)

/*-------------------------------------------------
/ Elvira's House of Horrors (Stern, 2019) - Premium / Limited Edition
/ System 3.86. One code for every model (folder elvira3; it calls itself ELVIRA'S HOUSE OF HORRORS
/ PRE, and has the Blood Red Kiss LE's title and scenes and the 40th Anniversary's attract); there
/ is no Pro. Numbered as Foo Fighters: coins 106 (left), 107 (right), 108 (center), 109 (fourth;
/ Fifth 110, Sixth 112), start 103, tournament 104, the Lockdown Button 100, ticket notch 113,
/ tilt 111, slam 114; the CPU board's 1001-1024, interlock 1024. Two flippers. Six balls.
/ Boards: cabinet (1), lower and upper playfield (8, 9). Node 9 runs four motors itself, mechs 0-3:
/ the crypt, two drive lines (-1 toward Crypt Motor Sw 1, 77, +1 toward Sw 3, 79; it parks on Sw 2,
/ 78), and three that turn one way only (+1 while they run; the game names the switch each run
/ stops on): the house diverter (Up 52, Down 53), the house ramp (Up 49, Down 50) and the turret
/ (Turret Opto 1-4, 57-60). Lamps to 195 (the cabinet's coin door GI 170, the flashers 180-195);
/ the backbox speaker lights are lamps 220-288 (node 7, an optional board fitted here); the
/ topper (node 12, optional) is fitted too: lamps 200-215 and its lid (coil 36, PinMAME's 54). Node
/ 14's LEDs (2000 on, optional) are not lamps. 7.3 GB in 9730 files, 44 of them ROMs:
/ ehoh_113h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(ehoh, "elvira3", 288, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 106, 107, 108, 109, 111, 114), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(ehoh_113h)
  ROM_REGION(0x0108e000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(9864d6c9) SHA1(b9bc0b29994c65d965240be96255df90f2631337))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(602a4db4) SHA1(e94da7754f849d2eabf7c3bcbd0cf123f21d54b2))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(c93b65c7) SHA1(7f14d24028c3f6993fb21e18e6ba57b74234d6cd))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(a5df0efa) SHA1(57fd6ac2fc46f64b2580feb4d4211fbe0e8243da))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(a0a9ebbc) SHA1(52cf1cbe0e6fe1c46531d7aa8efad38ca92d3b22))
    ROM_LOAD("game", 0x00071000, 0x0085d380, CRC(53704475) SHA1(8e8a206697dde2382e20bc8654acd8cb9df7f49d))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x008cf000, 0x00009e0c, CRC(1c7c9062) SHA1(f8bfd779eb679268e7ce095aff60a87421cd5f82))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x008d9000, 0x000092c8, CRC(04a4a598) SHA1(e9e9ab62ee5575045e69b48fb4009f064160c9a5))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x008e3000, 0x0000bfe5, CRC(c7726943) SHA1(70c8c602862704d49646b11ed2fb2837d951816c))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x008ef000, 0x00008784, CRC(82f2ccd7) SHA1(b9dc7612968728d4b3795cfcac1875f7d071b9a0))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x008f8000, 0x00009e0c, CRC(9b01982c) SHA1(25df27862e9a8f06f79c5562fe2d012ccaeadc7c))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00902000, 0x00008784, CRC(e4c8a021) SHA1(fc2862c537972dcd71ba8d4644c53f7a376e7fa1))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0090b000, 0x00008784, CRC(808d233c) SHA1(6c38d14f1c743e25f8de40d94b8d51679ed3119d))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00914000, 0x00008784, CRC(817467bf) SHA1(48dafccdeaed7aa66a8f53f4a1f46803a991b89e))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0091d000, 0x00011a12, CRC(d83cbf1f) SHA1(18aa0c46c1439bbf21208cce673ff11062cfd545))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x0092f000, 0x000092c8, CRC(a84d65d4) SHA1(81b93fb030e5729157374486c0d68041d9627463))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x00939000, 0x0000a950, CRC(e69e86ff) SHA1(e2e36e96121e1221d07560ced8f7096aff272e28))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00944000, 0x00009e0c, CRC(5e907815) SHA1(c99af1dbd852eda4eac4795a81cb527f05ff177a))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x0094e000, 0x0000cb29, CRC(6c2cb630) SHA1(c27c77779d8efa0196ad8af10cf838b4bd034541))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0095b000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0097c000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00aa8000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00c0f000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00c12000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00c2f000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00c9a000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00cb0000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00cb7000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00cd4000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00ce7000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00ceb000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00cfe000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00d4a000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00dc3000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00e21000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00f14000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00f3c000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00f6d000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00f85000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00f8a000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00fc2000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x01088000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x01089000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x0108d000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(ehoh, 113h, "Elvira's House of Horrors (Limited Edition 1.13.0)", 2019, "Stern", spike2, 0)

/*-------------------------------------------------
/ JAWS (Stern, 2024) - Premium / Limited Edition
/ One code for the Premium and the LE (folder jaws_le). Numbered as The Munsters: coins 96-99
/ (fifth 100, sixth 102), start 93, tournament 94, the Action Button 90 (the manual's Lockdown
/ Button), ticket notch 103, tilt 101, slam 104; the CPU board's 1001-1024. Two flippers below; the
/ Up Right Flipper Button (14) on the right button's second leaf works the Mid Right flipper (8, EOS
/ 23) and the upper playfield's right flipper (9, EOS 24). Six balls.
/ Boards: cabinet (1), Lower and Upper Playfield (8, 9). The shark fin runs along its track on a
/ motor the game drives line by line, as LED channels of the upper playfield's pinnode (node 9) to
/ its Serial Motor Driver board: Motor A Enable, Control 1A and 2A are mechs 1-3 (levels), between
/ Shark Position 1-7 (55-61), the table's to close. The shark itself rises and falls on a motor
/ switched as a coil (Shark Motor Up/Down, 13) between Shark Up-Mag (68) and Down-Mag (69). Lamps
/ to 204 on the fitted boards and the backbox speaker lights 220-288 (node 7, an optional board
/ fitted here); the topper (node 12, optional) is fitted: lamps 300-497, and with it the game has its
/ Exclusive Topper Mode. 7.3 GB in
/ 1081 files, 44 of them ROMs: jaws_102h/
/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(jaws, "jaws_le", 497, FLIP_L | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 14, 0, 24, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(jaws_102h)
  ROM_REGION(0x0107c000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(24be261d) SHA1(fb957d4f07344ab5a12a671029400efd49ecc7fa))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(29e98961) SHA1(5254f5532cca213fe6724e42185fb885f8f1ae12))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(91f0752d) SHA1(78b9860bfac11441822c67af38bf8259c4c6ed91))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(acafa1a3) SHA1(29a7e3051e593aac26682e7fc729af6ef2daa9ce))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(4dd38767) SHA1(ad5b555bcb2e633f5c8a5edf2bc3cb15f52a3caa))
    ROM_LOAD("game", 0x00071000, 0x0084b558, CRC(1dd076d1) SHA1(4fb9eaa46c4684372c5b0b34021f88c639ed952d))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x008bd000, 0x00009e0c, CRC(fcc05c83) SHA1(7e9b09461c316901308d2937f5925a01806dd8f0))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x008c7000, 0x000092c8, CRC(48027f08) SHA1(dde5facd4d036635cf47a2b7ded42c823f0e54eb))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x008d1000, 0x0000bfe5, CRC(e7978887) SHA1(c777f26c8d2c8d1ba309bedf9bb664053388f5e7))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x008dd000, 0x00008784, CRC(c4d564b6) SHA1(9addd190e2b24397722cefb719e97bf4970cba94))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x008e6000, 0x00009e0c, CRC(fa1b38b3) SHA1(1ab57507764225bff0fe18e1766e0857762fb435))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x008f0000, 0x00008784, CRC(131439d4) SHA1(0deeccbc5b1ebebe97f46ca76e446b350760957f))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x008f9000, 0x00008784, CRC(4b1f5ce5) SHA1(5c50ef5b6a99132f7c6b820efe47f91d909d6835))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00902000, 0x00008784, CRC(4d22fc00) SHA1(c39c65c72474f53bd9acf8780d5587b0d2b1de26))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0090b000, 0x00011a12, CRC(bf1dfa8a) SHA1(de9fce1bef165d74450174d4371368b313141d8e))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x0091d000, 0x000092c8, CRC(8bc004c8) SHA1(281164f8b73d24f35fb3fdf4084d1eafcba2331f))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x00927000, 0x0000a950, CRC(2dcee208) SHA1(40c388a1a9ac8949077629b1ae5139b39b193331))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00932000, 0x00009e0c, CRC(a5d0479f) SHA1(cfa05c41cabf510c80c76168b0e06bb78877c860))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x0093c000, 0x0000cb29, CRC(ac11e0ef) SHA1(e625f5fb4dbb7a1ca68e9808cd3603618639ef81))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00949000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0096a000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00a96000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00bfd000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00c00000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00c1d000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00c88000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00c9e000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00ca5000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00cc2000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00cd5000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00cd9000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00cec000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00d38000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00db1000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00e0f000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00f02000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00f2a000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00f5b000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00f73000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00f78000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00fb0000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x01076000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x01077000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x0107b000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(jaws, 102h, "JAWS (Limited Edition 1.02.0)", 2024, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ JAWS (Stern, 2024) - Pro
/ Its own program (JAWS PRO, folder jaws_pro) and conagent; the other 42 ROMs are the LE's. The
/ LE's cabinet numbers and shark fin (node 9's motor channel 0 between Shark Position 1 and 7,
/ 55-61: mech 0), without the upper playfield (its flipper: coil 9, EOS 24; switches 80-82; lamps
/ 170-176, 203, 204), the shark's motor (13; Shark Up-Mag 68, Down-Mag 69, Shark Hit 70) and the
/ 3-bank's drop coil (17: its 36-38 are standups); no Orca backboard lights (156, 157), Mid Right
/ Spotlight (189) or Backpanel Ramp Flash (199). The Up Right Flipper Button (14) on the right
/ button's second leaf works the Mid Right flipper alone (8, EOS 23). Six balls. Lamps to 201, 423
/ LED channels; the optional boards as the LE's (speaker lights, node 7, 220-288; topper,
/ node 12, 300-497), fitted. The set is named as upstream's are: a Limited Edition with h (jaws_102h), the Pro
/ without. 7.3 GB in 1081 files, 44 of them ROMs: jaws_102/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(jaws_102, "jaws_pro", 497, FLIP_L | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 14, 0, 23, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(jaws_102)
  ROM_REGION(0x01071000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(24be261d) SHA1(fb957d4f07344ab5a12a671029400efd49ecc7fa))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(29e98961) SHA1(5254f5532cca213fe6724e42185fb885f8f1ae12))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(91f0752d) SHA1(78b9860bfac11441822c67af38bf8259c4c6ed91))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(acafa1a3) SHA1(29a7e3051e593aac26682e7fc729af6ef2daa9ce))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(471a7f27) SHA1(b5a672c92f290a43ae3ed2de32ff7799a6b26879))
    ROM_LOAD("game", 0x00071000, 0x00840858, CRC(6ef46320) SHA1(7b72453709dea746584556e44e5ab59294518d85))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x008b2000, 0x00009e0c, CRC(fcc05c83) SHA1(7e9b09461c316901308d2937f5925a01806dd8f0))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x008bc000, 0x000092c8, CRC(48027f08) SHA1(dde5facd4d036635cf47a2b7ded42c823f0e54eb))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x008c6000, 0x0000bfe5, CRC(e7978887) SHA1(c777f26c8d2c8d1ba309bedf9bb664053388f5e7))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x008d2000, 0x00008784, CRC(c4d564b6) SHA1(9addd190e2b24397722cefb719e97bf4970cba94))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x008db000, 0x00009e0c, CRC(fa1b38b3) SHA1(1ab57507764225bff0fe18e1766e0857762fb435))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x008e5000, 0x00008784, CRC(131439d4) SHA1(0deeccbc5b1ebebe97f46ca76e446b350760957f))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x008ee000, 0x00008784, CRC(4b1f5ce5) SHA1(5c50ef5b6a99132f7c6b820efe47f91d909d6835))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x008f7000, 0x00008784, CRC(4d22fc00) SHA1(c39c65c72474f53bd9acf8780d5587b0d2b1de26))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x00900000, 0x00011a12, CRC(bf1dfa8a) SHA1(de9fce1bef165d74450174d4371368b313141d8e))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x00912000, 0x000092c8, CRC(8bc004c8) SHA1(281164f8b73d24f35fb3fdf4084d1eafcba2331f))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0091c000, 0x0000a950, CRC(2dcee208) SHA1(40c388a1a9ac8949077629b1ae5139b39b193331))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00927000, 0x00009e0c, CRC(a5d0479f) SHA1(cfa05c41cabf510c80c76168b0e06bb78877c860))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x00931000, 0x0000cb29, CRC(ac11e0ef) SHA1(e625f5fb4dbb7a1ca68e9808cd3603618639ef81))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0093e000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x0095f000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00a8b000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00bf2000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00bf5000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00c12000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00c7d000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00c93000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00c9a000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00cb7000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00cca000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00cce000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00ce1000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00d2d000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00da6000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00e04000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00ef7000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00f1f000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00f50000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00f68000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00f6d000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00fa5000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x0106b000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x0106c000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x01070000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(jaws_102, "JAWS (Pro 1.02.0)", 2024, "Stern", spike2, 0)

/*-------------------------------------------------
/ Led Zeppelin (Stern, 2020) - Premium / Limited Edition
/ One code for the Premium and the LE (folder led_zeppelin_le; it calls itself LED ZEPPELIN LE and
/ stops on a Pro: "PRE/LE CODE PRESENT ON PRO GAME"; the Pro has its own). Its own cabinet
/ numbers: coins 91 (left), 92 (right), 93 (center), 94 (fourth; fifth 95, sixth 97), start 88,
/ tournament 89, the Lockdown Button 85, ticket notch 98, tilt 96, slam 99; the CPU board's
/ 101-124, interlock 124. An upper right flipper (button 14, EOS 24; coil 9). Six balls.
/ Boards: cabinet (1), lower and upper playfield (8, 9). Electric Magic (Premium/LE) is plain
/ drivers and switches: its motor (24) runs between Electric Magic Motor Up (70) and Down (71),
/ the table's to close, with its magnet (25), backstop (26) and spinner, magnet and entrance optos
/ (66-68). Lamps to 174 on the game's own boards, the cabinet's expressive lighting 200-487 (node 2)
/ and the backbox speaker lights 500-568 (node 7), both optional boards fitted here, as is the topper
/ (node 12: lamps 180-195 and two hobby servos, Left and Right, coils 29 and 30).
/ 4.2 GB in 501 files, 44 of them ROMs: lz_122h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(lz, "led_zeppelin_le", 568, FLIP_L | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 14, 0, 24, 91, 92, 93, 94, 96, 99), SPIKE2_BOARD(2) | SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(lz_122h)
  ROM_REGION(0x04a72000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(9812969d) SHA1(b6285837fd10c6a55f1bd0d311a6f8a5b2d5911b))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(bb9a1f92) SHA1(586f4a4258974555903c52af6dd0aca9b611dbed))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(e4b112e4) SHA1(9569daf3450fb4db6f36e06353d5003eef01b945))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(92d91c64) SHA1(cf5a13f05345605f6d9f9331c8ed03704edddec3))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(81cca2e8) SHA1(90bc94bbe0e996342eb5a3d44ce4557338aeb93d))
    ROM_LOAD("game", 0x00071000, 0x0424160c, CRC(74776f62) SHA1(b6fe09cd662926f85353466b4115963e66e19f6d))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x042b3000, 0x00009e0c, CRC(900cacdd) SHA1(41b323ab822e798e327503e885c95bb7ddbc42ab))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x042bd000, 0x000092c8, CRC(38df4024) SHA1(2ef16248b0ccb8283d475f298bcb878d7cc484e4))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x042c7000, 0x0000bfe5, CRC(f9c29c54) SHA1(4fe69b5a6c48a0e855f4fff09a42d8598cdd1d51))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x042d3000, 0x00008784, CRC(71eefb15) SHA1(98f94e7140aca11d92ba4f1f47a998cf4a8e4366))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x042dc000, 0x00009e0c, CRC(d7859c5f) SHA1(db114b110b754c2a2404112501926a3547ec7e9f))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x042e6000, 0x00008784, CRC(ed09389b) SHA1(d8102e01a861351039b380e6c72351d1c962886a))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x042ef000, 0x00008784, CRC(d05e3157) SHA1(0fbc8e3c1531f0111cf01d307d22ded9715c8156))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x042f8000, 0x00008784, CRC(3cf2191e) SHA1(d1b56a028ff03ec09aba9a16917d5cb3fd9eb56d))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x04301000, 0x00011a12, CRC(335831f4) SHA1(c377dd2b102b4b1c6e47a73f72fc3baad01886ef))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x04313000, 0x000092c8, CRC(0db45731) SHA1(f3e7d3bd7710b472d41b5ccc6a9bca22404f8160))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0431d000, 0x0000a950, CRC(1b232643) SHA1(677189e3e9ba5181eea72ade05524fb1b96c8c24))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x04328000, 0x00009e0c, CRC(3efaa8de) SHA1(5a74354cbbadd09382de11790b27abb1dbe2dd12))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x04332000, 0x0000cb29, CRC(cd465967) SHA1(6f4f9856c6fbb0d02485c15f9ccf370387ef820a))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0433f000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x04360000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x0448c000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x045f3000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x045f6000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x04613000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x0467e000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x04694000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x0469b000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x046b8000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x046cb000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x046cf000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x046e2000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x0472e000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x047a7000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x04805000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x048f8000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x04920000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x04951000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x04969000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x0496e000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x049a6000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x04a6c000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x04a6d000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x04a71000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(lz, 122h, "Led Zeppelin (Limited Edition 1.22.0)", 2020, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ Led Zeppelin (Stern, 2020) - Pro
/ Its own program and conagent (folder led_zeppelin_pro; it calls itself LED ZEPPELIN PRO and has the
/ alert "PRE/LE CODE PRESENT ON PRO GAME"); the other 42 ROMs, the root files and the kernel are the
/ Premium/LE's. The LE's cabinet numbers, upper right flipper (14, EOS 24, coil 9) and boards, without
/ Electric Magic (no motor 24, magnet 25 or backstop 26; no switches 66-68, 70, 71; its lamps 75-84
/ gone, 137-139 unnumbered) or the backpanel's song lamps (141-150). Switch 61 is the Hermit Target
/ (the LE's Side Ramp Exit Opto) and lamp 26 UK 1971 (the LE's Electric Magic insert). Six balls.
/ 20 coils, 91 switches, 480 LED channels, lamps to 174 and the LE's cabinet and speaker lights and
/ topper. The
/ set is named as upstream's are: a Limited Edition with h (lz_122h), the Pro without. 4.2 GB in 501
/ files, 44 of them ROMs: lz_122/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(lz_122, "led_zeppelin_pro", 568, FLIP_L | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 14, 0, 24, 91, 92, 93, 94, 96, 99), SPIKE2_BOARD(2) | SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(lz_122)
  ROM_REGION(0x04a63000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(9812969d) SHA1(b6285837fd10c6a55f1bd0d311a6f8a5b2d5911b))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(bb9a1f92) SHA1(586f4a4258974555903c52af6dd0aca9b611dbed))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(e4b112e4) SHA1(9569daf3450fb4db6f36e06353d5003eef01b945))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(92d91c64) SHA1(cf5a13f05345605f6d9f9331c8ed03704edddec3))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(96a107b8) SHA1(8dbd79c705f80208dc1afed821a4be5144d7ccf6))
    ROM_LOAD("game", 0x00071000, 0x04232b28, CRC(abd71c06) SHA1(c7d18db97aa783fc1af2e8ce1a4c646f4ecdbb9a))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x042a4000, 0x00009e0c, CRC(900cacdd) SHA1(41b323ab822e798e327503e885c95bb7ddbc42ab))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x042ae000, 0x000092c8, CRC(38df4024) SHA1(2ef16248b0ccb8283d475f298bcb878d7cc484e4))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x042b8000, 0x0000bfe5, CRC(f9c29c54) SHA1(4fe69b5a6c48a0e855f4fff09a42d8598cdd1d51))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x042c4000, 0x00008784, CRC(71eefb15) SHA1(98f94e7140aca11d92ba4f1f47a998cf4a8e4366))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x042cd000, 0x00009e0c, CRC(d7859c5f) SHA1(db114b110b754c2a2404112501926a3547ec7e9f))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x042d7000, 0x00008784, CRC(ed09389b) SHA1(d8102e01a861351039b380e6c72351d1c962886a))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x042e0000, 0x00008784, CRC(d05e3157) SHA1(0fbc8e3c1531f0111cf01d307d22ded9715c8156))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x042e9000, 0x00008784, CRC(3cf2191e) SHA1(d1b56a028ff03ec09aba9a16917d5cb3fd9eb56d))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x042f2000, 0x00011a12, CRC(335831f4) SHA1(c377dd2b102b4b1c6e47a73f72fc3baad01886ef))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x04304000, 0x000092c8, CRC(0db45731) SHA1(f3e7d3bd7710b472d41b5ccc6a9bca22404f8160))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0430e000, 0x0000a950, CRC(1b232643) SHA1(677189e3e9ba5181eea72ade05524fb1b96c8c24))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x04319000, 0x00009e0c, CRC(3efaa8de) SHA1(5a74354cbbadd09382de11790b27abb1dbe2dd12))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x04323000, 0x0000cb29, CRC(cd465967) SHA1(6f4f9856c6fbb0d02485c15f9ccf370387ef820a))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x04330000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x04351000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x0447d000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x045e4000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x045e7000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x04604000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x0466f000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x04685000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x0468c000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x046a9000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x046bc000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x046c0000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x046d3000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x0471f000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x04798000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x047f6000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x048e9000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x04911000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x04942000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x0495a000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x0495f000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x04997000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x04a5d000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x04a5e000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x04a62000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(lz_122, "Led Zeppelin (Pro 1.22.0)", 2020, "Stern", spike2, 0)

/*-------------------------------------------------
/ The Mandalorian (Stern, 2021) - Premium / Limited Edition
/ One code for the Premium and the LE (folder mando_le, boot screen MANDO PRE/LE; Stern releases
/ the Pro's code apart). Numbered as
/ Deadpool: coins 86-89 (fifth 90, sixth 92), start 83, tournament 84, the Lockdown Button 80,
/ ticket notch 93, tilt 91, slam 94; the CPU board's 101-124, the interlock 124. The mini
/ playfield's two flippers on the buttons' second leaves (13, 14; coils 8, 9; no EOS switches).
/ Six balls. Boards: cabinet (1), lower and upper playfield (8, 9); the QR scanner (4) is optional and
/ stays dark. The topper (12), optional too, is fitted: lamps 200-295 (green, red, blue) and a 1280x800
/ screen on the HDMI output, display 1 (scores, the Beskar meter, a hologram). The upper playfield's
/ pinnode drives two motors as LED channels: the mini playfield's (CW, CCW: Mini PF Up 68 / Down 69)
/ and the Razor Crest's (FORWARD, BACKWARD), both pairs numbered 173 and 174 in the game's own tables:
/ lamp 173's level is MINI PF CW's, its on/off bit either line's (174 the same), so a table cannot yet
/ tell the two motors apart. Lamps to 171 otherwise. 4.2 GB in 1224 files, 44 of them ROMs: mando_145h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT_TOPPER(mando, "mando_le", 295, FLIP_L | FLIP_UL | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 14, 0, 0, 86, 87, 88, 89, 91, 94), SPIKE2_BOARD(12))
ROM_START(mando_145h)
  ROM_REGION(0x00efa000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(3c5efd4d) SHA1(c500963554efa8fb0a4a505ca7724ae8cc0d61f4))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(1cf547bc) SHA1(bd36249443eff2ac8123373820d16c57cf35ae5c))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(2d727dde) SHA1(b8effa72c90f91bd939a1875f44e1e437b750578))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(1508bae3) SHA1(521edd859c9f417b7a70a7f0c190e7b1569a0315))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(c25a5103) SHA1(52f89eaa18a4bfc2107b3dc903d57c21473d3945))
    ROM_LOAD("game", 0x00071000, 0x006c9ab0, CRC(c4dfbe55) SHA1(e21af477471be94575e4dfaaacb18aa548735f25))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x0073b000, 0x00009e0c, CRC(acc35e9f) SHA1(6ee0fe91114c67c3615183ebcc0ac8ed7c17c80e))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00745000, 0x000092c8, CRC(dd7e60a4) SHA1(5fccc97249fe6e33bee816416d74d0a8efd377bf))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x0074f000, 0x0000bfe5, CRC(53c95a5d) SHA1(2ad4d5ecce383010d7b48227fa5a72e078623e9f))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x0075b000, 0x00008784, CRC(8558aa17) SHA1(0a500ed14e2011763da3f9c6d4e32cbbab599054))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x00764000, 0x00009e0c, CRC(aa811c98) SHA1(0277f05cd39ef1619629128de6b66c9e455328b4))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x0076e000, 0x00008784, CRC(e42fe7d0) SHA1(839c46e133a0703fca45c970d59ba6541eab2db2))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x00777000, 0x00008784, CRC(f5dfa949) SHA1(3fcac0785d8ffd59ddbb126bdd09acbf6d794872))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00780000, 0x00008784, CRC(b6345a04) SHA1(0f1733003598184f12f23e8c826e18c40be2bbfb))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x00789000, 0x00011a12, CRC(0d047525) SHA1(cd2dfd0a6a6a8ee812b163e9b55812c0ee34adaa))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x0079b000, 0x000092c8, CRC(7467ecf1) SHA1(2b3770a670605d0eaf54423ac1afc3f92731e498))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x007a5000, 0x0000a950, CRC(c8c94cbf) SHA1(392325823a98b9e24df0a08aaf55c0076f1460c7))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x007b0000, 0x00009e0c, CRC(904f9167) SHA1(4a9dbba35c96841fb8faa2ffd7e256fa11e3a0fc))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x007ba000, 0x0000cb29, CRC(eaab83d2) SHA1(9f12563ba6eb60eed5d12f7efa2628f98d074201))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x007c7000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x007e8000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00914000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00a7b000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00a7e000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00a9b000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00b06000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00b1c000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00b23000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00b40000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00b53000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00b57000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00b6a000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00bb6000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00c2f000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00c8d000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00d80000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00da8000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00dd9000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00df1000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00df6000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00e2e000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00ef4000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00ef5000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00ef9000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(mando, 145h, "The Mandalorian (Limited Edition 1.45.0)", 2021, "Stern", spike2_topper, 0)

/*-------------------------------------------------------------------
/ The Mandalorian (Stern, 2021) - Pro
/ Its own program and conagent (folder mando_pro, boot screen MANDO PRO); the other 42 ROMs, the
/ root files and the kernel are the Premium/LE's. The LE's cabinet numbers (coins 86-89, START 83,
/ the Lockdown Button 80, tilt 91, slam 94, the interlock 124) and boards (1, 8, 9; the QR scanner and
/ the topper optional; the topper and its screen are fitted as the LE's: lamps 200-295). Its mini
/ playfield (diverter 21, enter opto 66) has one flipper, the Upper
/ Right Flipper (14, coil 9, no EOS switch), and Encounter Targets 1-6 (70-75) and an Encounter Back
/ Entrance (62); no mini playfield left flipper (13, coil 8), motor (Mini PF Up 68 / Down 69, CW and
/ CCW) or Razor Crest motor (the LE's LED lines 173-174), no Right Scoop (coil 13, opto 55), Magnet
/ (16) or Right Up Post (19). The LE's left scoop is its Left Eject (37, coil 14), the LE's right
/ scoop lights the U-turn's (93-98, flash 170). Six balls. 17 coils, 99 switches, 226 LED channels,
/ lamps to 171. The set is named as upstream's are: a Limited Edition with h (mando_145h), the Pro
/ without. 4.2 GB in 1224 files, 44 of them ROMs: mando_145/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT_TOPPER(mando_145, "mando_pro", 295, FLIP_L | FLIP_UR, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 14, 0, 0, 86, 87, 88, 89, 91, 94), SPIKE2_BOARD(12))
ROM_START(mando_145)
  ROM_REGION(0x00ef8000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(3c5efd4d) SHA1(c500963554efa8fb0a4a505ca7724ae8cc0d61f4))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(1cf547bc) SHA1(bd36249443eff2ac8123373820d16c57cf35ae5c))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(2d727dde) SHA1(b8effa72c90f91bd939a1875f44e1e437b750578))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(1508bae3) SHA1(521edd859c9f417b7a70a7f0c190e7b1569a0315))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(ae777219) SHA1(d4601f70aa8e5f347cfdcb52bfec8ce8ed6cea61))
    ROM_LOAD("game", 0x00071000, 0x006c7ab0, CRC(e062d591) SHA1(8267d649b849df590b5c6b2c14e43e97edffdda1))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00739000, 0x00009e0c, CRC(acc35e9f) SHA1(6ee0fe91114c67c3615183ebcc0ac8ed7c17c80e))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00743000, 0x000092c8, CRC(dd7e60a4) SHA1(5fccc97249fe6e33bee816416d74d0a8efd377bf))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x0074d000, 0x0000bfe5, CRC(53c95a5d) SHA1(2ad4d5ecce383010d7b48227fa5a72e078623e9f))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00759000, 0x00008784, CRC(8558aa17) SHA1(0a500ed14e2011763da3f9c6d4e32cbbab599054))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x00762000, 0x00009e0c, CRC(aa811c98) SHA1(0277f05cd39ef1619629128de6b66c9e455328b4))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x0076c000, 0x00008784, CRC(e42fe7d0) SHA1(839c46e133a0703fca45c970d59ba6541eab2db2))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x00775000, 0x00008784, CRC(f5dfa949) SHA1(3fcac0785d8ffd59ddbb126bdd09acbf6d794872))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x0077e000, 0x00008784, CRC(b6345a04) SHA1(0f1733003598184f12f23e8c826e18c40be2bbfb))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x00787000, 0x00011a12, CRC(0d047525) SHA1(cd2dfd0a6a6a8ee812b163e9b55812c0ee34adaa))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x00799000, 0x000092c8, CRC(7467ecf1) SHA1(2b3770a670605d0eaf54423ac1afc3f92731e498))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x007a3000, 0x0000a950, CRC(c8c94cbf) SHA1(392325823a98b9e24df0a08aaf55c0076f1460c7))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x007ae000, 0x00009e0c, CRC(904f9167) SHA1(4a9dbba35c96841fb8faa2ffd7e256fa11e3a0fc))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x007b8000, 0x0000cb29, CRC(eaab83d2) SHA1(9f12563ba6eb60eed5d12f7efa2628f98d074201))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x007c5000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x007e6000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00912000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00a79000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00a7c000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00a99000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00b04000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00b1a000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00b21000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00b3e000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00b51000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00b55000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00b68000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00bb4000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00c2d000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00c8b000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00d7e000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00da6000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00dd7000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00def000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00df4000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00e2c000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00ef2000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00ef3000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00ef7000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(mando_145, "The Mandalorian (Pro 1.45.0)", 2021, "Stern", spike2_topper, 0)

/*-------------------------------------------------
/ The Uncanny X-Men (Stern, 2024) - Premium / Limited Edition
/ One code for the Premium and the LE (folder uncanny_xmen_le; the Pro has its own). Numbered as
/ The Munsters: coins 96 (left), 97 (right), 98 (center), 99 (fourth; Fifth 100, Sixth 102), start
/ 93, tournament 94, Action Button 90, ticket notch 103, tilt 101, slam 104; the CPU board's
/ 1001-1024, interlock 1024. Two flippers and the Danger Room's mini flipper (DR Flipper, coil 8)
/ on the left button's second leaf (DR Left Flipper Button 13, DR Flipper EOS 23). Six balls.
/ Boards: cabinet (1), QR scanner (4), Playfield Bot and Top (8, 9), node firmware 1.33. The
/ Sentinel head rides a cam a plain driver turns (Sentinel Motor 13) between Sentinel Head Down
/ (72) and Up (71), the table's to close. Lamps to 292 (the shooter bezel, cabinet board), with the
/ backbox speaker lights 220-288 (node 7, an optional board fitted here); the topper (node 12,
/ optional) is fitted too: lamps 400-404 and a motor the library moves (mech 1) between its Optos 1-3
/ (120-122). 3.3 GB in 640 files, 44
/ of them ROMs: uxm_098h/ or a zip,
/ with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(uxm, "uncanny_xmen_le", 404, FLIP_L | FLIP_UL, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 0, 23, 0, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(uxm_098h)
  ROM_REGION(0x00e62000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(d74bdcbe) SHA1(90329bc5134baf6efb06b9e08b57b99469d4d742))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(9ccc104f) SHA1(f2e2a3fb49d5e55b2576d45f43ccc90cfc314aea))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(b2ebe373) SHA1(abcfc8656970ca85ad202a46c6fe3ad69c331518))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(f35efe32) SHA1(97e9314b1d2088bba5fed0840f358d0d66cf9ab2))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(ac6ffa64) SHA1(f24bc9c0c2a5822c584f71d5a4fb7616c1a783ca))
    ROM_LOAD("game", 0x00071000, 0x00631598, CRC(31262ae3) SHA1(0d33470241a7143cfe7b9e39dbcdea83ba6a5b95))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x006a3000, 0x00009e0c, CRC(8dd0e97e) SHA1(f73cd1e5fcceddd293a2540e043e66be1233f2cc))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x006ad000, 0x000092c8, CRC(0830f5c5) SHA1(e63cb1d6c3463a2147f87afaf060069b1b154b7a))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x006b7000, 0x0000bfe5, CRC(ed76d549) SHA1(1110940f1ac044cd819176afd1af641f2323eb8d))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x006c3000, 0x00008784, CRC(c7644cae) SHA1(9f65d71353040ca449647c77354f541673f8dd34))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x006cc000, 0x00009e0c, CRC(9f465d7a) SHA1(31e6b73cfa2c41aa0bef2e86468c38049eb7bc6a))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x006d6000, 0x00008784, CRC(a6bc8ac1) SHA1(4dd106c6e932d1ea20bc6dc35b8b7926353a16cc))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x006df000, 0x00008784, CRC(13bcb6c7) SHA1(bb47431720e46d3051d0ae364b4cbe37c2e8c21a))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x006e8000, 0x00008784, CRC(9181b57a) SHA1(2fa7ef41dd2b2020b579db12bed0cb1067b18d2d))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x006f1000, 0x00011a12, CRC(3969be4d) SHA1(cd96bedf1e3c137bbf88628839f94dc2919a725d))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x00703000, 0x000092c8, CRC(1ae48f24) SHA1(de04bb557e906dc4ab66190bead8ee00c4c4b4e1))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0070d000, 0x0000a950, CRC(dfb8c9d6) SHA1(896151cc4eeb9968a253102ea806fbc999743bdd))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00718000, 0x00009e0c, CRC(fc5ede5d) SHA1(b841753919df57a56a5b19f4495ca3567827cc9d))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x00722000, 0x0000cb29, CRC(08f0f41a) SHA1(1cd70fbcda854b8b9ce273844e9ec90a07ceb3d4))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0072f000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00750000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x0087c000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x009e3000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x009e6000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00a03000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00a6e000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00a84000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00a8b000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00aa8000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00abb000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00abf000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00ad2000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00b1e000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00b97000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00bf5000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00ce8000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00d10000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00d41000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d59000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d5e000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00d96000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e5c000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e5d000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e61000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(uxm, 098h, "The Uncanny X-Men (Limited Edition 0.98.0)", 2024, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ The Uncanny X-Men (Stern, 2024) - Pro
/ Its own program and conagent (folder uncanny_xmen_pro; it calls itself Uncanny X-Men PRO and has
/ the alert "PRE/LE CODE PRESENT ON PRO GAME"); the other 42 ROMs (node firmware 1.33), the root
/ files and the kernel are the LE 0.98.0's. The LE's cabinet numbers, Danger Room flipper (13, EOS
/ 23; coil 8), Sentinel jaw, mouth and targets, magnet, Cerebro, diverter and lamps to 292, without
/ the Sentinel head's motor (13; Head Up 71, Down 72), finger (15) and hand (21), and Beast's Lab's
/ captive ball switches (75-77) and their LEDs (133-135). 103 switches, 18 coils, 209 LED channels,
/ boards 1, 4, 8, 9, and the LE's topper (12; its motor mech 0 here). The set is named as upstream's
/ are: a Limited Edition with h (uxm_098h), the
/ Pro without. 3.3 GB in 640 files, 44 of them ROMs: uxm_098/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT(uxm_098, "uncanny_xmen_pro", 404, FLIP_L | FLIP_UL, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 0, 23, 0, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(uxm_098)
  ROM_REGION(0x00e57000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(d74bdcbe) SHA1(90329bc5134baf6efb06b9e08b57b99469d4d742))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(9ccc104f) SHA1(f2e2a3fb49d5e55b2576d45f43ccc90cfc314aea))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(b2ebe373) SHA1(abcfc8656970ca85ad202a46c6fe3ad69c331518))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(f35efe32) SHA1(97e9314b1d2088bba5fed0840f358d0d66cf9ab2))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(7ba18f33) SHA1(2a1eff1765d23c9eb74bd17b4694eee359e8a68c))
    ROM_LOAD("game", 0x00071000, 0x00626a88, CRC(92686a47) SHA1(70e70d457c1a51d6aa146d0b70b04b99c442af4c))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00698000, 0x00009e0c, CRC(8dd0e97e) SHA1(f73cd1e5fcceddd293a2540e043e66be1233f2cc))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x006a2000, 0x000092c8, CRC(0830f5c5) SHA1(e63cb1d6c3463a2147f87afaf060069b1b154b7a))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x006ac000, 0x0000bfe5, CRC(ed76d549) SHA1(1110940f1ac044cd819176afd1af641f2323eb8d))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x006b8000, 0x00008784, CRC(c7644cae) SHA1(9f65d71353040ca449647c77354f541673f8dd34))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x006c1000, 0x00009e0c, CRC(9f465d7a) SHA1(31e6b73cfa2c41aa0bef2e86468c38049eb7bc6a))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x006cb000, 0x00008784, CRC(a6bc8ac1) SHA1(4dd106c6e932d1ea20bc6dc35b8b7926353a16cc))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x006d4000, 0x00008784, CRC(13bcb6c7) SHA1(bb47431720e46d3051d0ae364b4cbe37c2e8c21a))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x006dd000, 0x00008784, CRC(9181b57a) SHA1(2fa7ef41dd2b2020b579db12bed0cb1067b18d2d))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x006e6000, 0x00011a12, CRC(3969be4d) SHA1(cd96bedf1e3c137bbf88628839f94dc2919a725d))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x006f8000, 0x000092c8, CRC(1ae48f24) SHA1(de04bb557e906dc4ab66190bead8ee00c4c4b4e1))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x00702000, 0x0000a950, CRC(dfb8c9d6) SHA1(896151cc4eeb9968a253102ea806fbc999743bdd))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x0070d000, 0x00009e0c, CRC(fc5ede5d) SHA1(b841753919df57a56a5b19f4495ca3567827cc9d))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x00717000, 0x0000cb29, CRC(08f0f41a) SHA1(1cd70fbcda854b8b9ce273844e9ec90a07ceb3d4))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x00724000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x00745000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00871000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x009d8000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x009db000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x009f8000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00a63000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00a79000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00a80000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00a9d000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00ab0000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00ab4000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00ac7000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00b13000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00b8c000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00bea000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00cdd000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00d05000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00d36000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00d4e000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00d53000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00d8b000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00e51000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00e52000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00e56000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(uxm_098, "The Uncanny X-Men (Pro 0.98.0)", 2024, "Stern", spike2, 0)

/*-------------------------------------------------------------------
/ The Uncanny X-Men, Animated Series MOD (Silentcorp) on 0.98.0, the
/ LE (uxm_098hc) and the Pro (uxm_098c): Stern's cards with other
/ videos, pictures, sounds and some other texts. The ROMs are the stock
/ sets' but for the game, which has the new texts, its check of its own
/ files passed over and one more segment, code and data in one, after
/ its own (spike2_linux::load_elf). Same devices and switches. Named as
/ upstream names Stern's Colored MODs (xmn_151hc, xmn_151c): clones of
/ the stock sets, the year the MOD's own (its program 2026-10-12).
/-------------------------------------------------------------------*/
SPIKE2_INIT(uxm_098hc, "uncanny_xmen_le", 404, FLIP_L | FLIP_UL, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 0, 23, 0, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(uxm_098hc)
  ROM_REGION(0x00ece000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(d74bdcbe) SHA1(90329bc5134baf6efb06b9e08b57b99469d4d742))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(9ccc104f) SHA1(f2e2a3fb49d5e55b2576d45f43ccc90cfc314aea))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(b2ebe373) SHA1(abcfc8656970ca85ad202a46c6fe3ad69c331518))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(f35efe32) SHA1(97e9314b1d2088bba5fed0840f358d0d66cf9ab2))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(ac6ffa64) SHA1(f24bc9c0c2a5822c584f71d5a4fb7616c1a783ca))
    ROM_LOAD("game", 0x00071000, 0x0069e000, CRC(6e2e1981) SHA1(2133144d90b945da2c57df3cc13bf67b6e978365))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x0070f000, 0x00009e0c, CRC(8dd0e97e) SHA1(f73cd1e5fcceddd293a2540e043e66be1233f2cc))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00719000, 0x000092c8, CRC(0830f5c5) SHA1(e63cb1d6c3463a2147f87afaf060069b1b154b7a))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00723000, 0x0000bfe5, CRC(ed76d549) SHA1(1110940f1ac044cd819176afd1af641f2323eb8d))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x0072f000, 0x00008784, CRC(c7644cae) SHA1(9f65d71353040ca449647c77354f541673f8dd34))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x00738000, 0x00009e0c, CRC(9f465d7a) SHA1(31e6b73cfa2c41aa0bef2e86468c38049eb7bc6a))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00742000, 0x00008784, CRC(a6bc8ac1) SHA1(4dd106c6e932d1ea20bc6dc35b8b7926353a16cc))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0074b000, 0x00008784, CRC(13bcb6c7) SHA1(bb47431720e46d3051d0ae364b4cbe37c2e8c21a))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00754000, 0x00008784, CRC(9181b57a) SHA1(2fa7ef41dd2b2020b579db12bed0cb1067b18d2d))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0075d000, 0x00011a12, CRC(3969be4d) SHA1(cd96bedf1e3c137bbf88628839f94dc2919a725d))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x0076f000, 0x000092c8, CRC(1ae48f24) SHA1(de04bb557e906dc4ab66190bead8ee00c4c4b4e1))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x00779000, 0x0000a950, CRC(dfb8c9d6) SHA1(896151cc4eeb9968a253102ea806fbc999743bdd))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00784000, 0x00009e0c, CRC(fc5ede5d) SHA1(b841753919df57a56a5b19f4495ca3567827cc9d))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x0078e000, 0x0000cb29, CRC(08f0f41a) SHA1(1cd70fbcda854b8b9ce273844e9ec90a07ceb3d4))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0079b000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x007bc000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x008e8000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00a4f000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00a52000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00a6f000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00ada000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00af0000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00af7000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00b14000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00b27000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00b2b000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00b3e000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00b8a000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00c03000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00c61000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00d54000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00d7c000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00dad000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00dc5000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00dca000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00e02000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00ec8000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00ec9000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00ecd000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEF(uxm, 098hc, 098h, "The Uncanny X-Men (Limited Edition 0.98.0, unofficial Animated Series MOD)", 2026, "Stern / Silentcorp", spike2, 0)

SPIKE2_INIT(uxm_098c, "uncanny_xmen_pro", 404, FLIP_L | FLIP_UL, SPIKE2_SWITCHES(9, 10, 11, 12, 13, 0, 23, 0, 96, 97, 98, 99, 101, 104), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(uxm_098c)
  ROM_REGION(0x00ed2000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(d74bdcbe) SHA1(90329bc5134baf6efb06b9e08b57b99469d4d742))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(9ccc104f) SHA1(f2e2a3fb49d5e55b2576d45f43ccc90cfc314aea))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(b2ebe373) SHA1(abcfc8656970ca85ad202a46c6fe3ad69c331518))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(f35efe32) SHA1(97e9314b1d2088bba5fed0840f358d0d66cf9ab2))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(7ba18f33) SHA1(2a1eff1765d23c9eb74bd17b4694eee359e8a68c))
    ROM_LOAD("game", 0x00071000, 0x006a2000, CRC(dcf664b6) SHA1(b5bbfa341d560b78b3a564b181fd7c0291ee1fd8))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00713000, 0x00009e0c, CRC(8dd0e97e) SHA1(f73cd1e5fcceddd293a2540e043e66be1233f2cc))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x0071d000, 0x000092c8, CRC(0830f5c5) SHA1(e63cb1d6c3463a2147f87afaf060069b1b154b7a))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00727000, 0x0000bfe5, CRC(ed76d549) SHA1(1110940f1ac044cd819176afd1af641f2323eb8d))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00733000, 0x00008784, CRC(c7644cae) SHA1(9f65d71353040ca449647c77354f541673f8dd34))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x0073c000, 0x00009e0c, CRC(9f465d7a) SHA1(31e6b73cfa2c41aa0bef2e86468c38049eb7bc6a))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00746000, 0x00008784, CRC(a6bc8ac1) SHA1(4dd106c6e932d1ea20bc6dc35b8b7926353a16cc))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0074f000, 0x00008784, CRC(13bcb6c7) SHA1(bb47431720e46d3051d0ae364b4cbe37c2e8c21a))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00758000, 0x00008784, CRC(9181b57a) SHA1(2fa7ef41dd2b2020b579db12bed0cb1067b18d2d))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x00761000, 0x00011a12, CRC(3969be4d) SHA1(cd96bedf1e3c137bbf88628839f94dc2919a725d))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x00773000, 0x000092c8, CRC(1ae48f24) SHA1(de04bb557e906dc4ab66190bead8ee00c4c4b4e1))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x0077d000, 0x0000a950, CRC(dfb8c9d6) SHA1(896151cc4eeb9968a253102ea806fbc999743bdd))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x00788000, 0x00009e0c, CRC(fc5ede5d) SHA1(b841753919df57a56a5b19f4495ca3567827cc9d))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x00792000, 0x0000cb29, CRC(08f0f41a) SHA1(1cd70fbcda854b8b9ce273844e9ec90a07ceb3d4))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x0079f000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x007c0000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x008ec000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00a53000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00a56000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00a73000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00ade000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00af4000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00afb000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00b18000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00b2b000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00b2f000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00b42000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00b8e000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00c07000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00c65000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00d58000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00d80000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00db1000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00dc9000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00dce000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00e06000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00ecc000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00ecd000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00ed1000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_CLONEDEFNV(uxm_098c, uxm_098, "The Uncanny X-Men (Pro 0.98.0, unofficial Animated Series MOD)", 2026, "Stern / Silentcorp", spike2, 0)

/*-------------------------------------------------
/ Venom (Stern, 2023) - Premium / Limited Edition
/ System 4.28. One code for the Premium and the LE (folder venom_le; it calls itself VENOM
/ PRE/LE). Numbered as Foo Fighters: coins 106 (left), 107 (right), 108 (center), 109 (fourth;
/ Fifth 110, Sixth 112), start 103, tournament 104, the Lockdown Button 100, ticket notch 113,
/ tilt 111, slam 114; the CPU board's 1001-1024, interlock 1024. Two flippers. Six balls.
/ Boards: cabinet (1), Lower and Upper Playfield (8, 9). The Premium/LE's toys: the moving 180
/ scoop - 180 SCOOP MOTOR (22) is a motor the game runs as a coil, with a board rule that stops it
/ when the target position's switch opens: SCOOP MOTOR 1, 2, 3 (84, 85, 87) are closed but while
/ the scoop stands at that position, the table's to open (the game homes it to 1 at power-on, a
/ 20 s run at most); the up/down ramp (RIGHT UP RAMP, 23), the UP POST (24), Carnage (15, 32 ms
/ full then a 5 s hold at 25%; CARNAGE BALL HOME 72, 50% and 75% optos 73, 74, CARNAGE AWAY 75).
/ Lamps to 263 on the fitted boards and the backbox speaker lights 420-488 (node 7, an optional
/ board fitted here); the topper (node 12, optional) is fitted: lamps 271-357, and with it Ghost
/ Rider is a character to choose.
/ A second display on the board's HDMI output: the game sets /dev/fb2 to 800x480 and plays its own
/ 800x480 clips there (30 symbiote loops, one scene): PinMAME display 1. It swaps both displays from
/ one thread, so ~28 LCD pictures a second is its full rate.
/ 4.6 GB in 978 files, 44 of them ROMs: venom_107h/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT_HDMI800(venom, "venom_le", 488, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 106, 107, 108, 109, 111, 114), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(venom_107h)
  ROM_REGION(0x00f0d000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(d445be6b) SHA1(93ca471baf35a4064abe9c82f35602f4a3331002))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(beb41026) SHA1(97e55411ff878b36739aa2a46c4a679669c46d31))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(9d3a88d0) SHA1(28697da8c96714aef3c966bd81cb3e2126cd6bde))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(bb88f81d) SHA1(72a9e471d102b5344434daa859195780e3b1e11d))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(213a311f) SHA1(a152b6bc4d282dbd565dab755fe4a043a9d4ec7c))
    ROM_LOAD("game", 0x00071000, 0x006dcb9c, CRC(262ed09c) SHA1(43ba72d8b82d8a912c3c28c4a7b46ac77d79680a))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x0074e000, 0x00009e0c, CRC(3b8605b9) SHA1(26062bc32cee25294be80cef91839400ad17eadf))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x00758000, 0x000092c8, CRC(f04a3f5f) SHA1(614831bcfee533ff72accba01e2a0c9480aef258))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00762000, 0x0000bfe5, CRC(a93fa794) SHA1(030587ad1c2a87f3d7959ac858dea0d71f6a1b54))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x0076e000, 0x00008784, CRC(e96eea21) SHA1(7d066b0ea0062411e9621c2d98aa77610b814b6c))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x00777000, 0x00009e0c, CRC(d1f06fc0) SHA1(8b0726e0b09f6bc47d503a30f503d31bc2ca66ac))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00781000, 0x00008784, CRC(85fc28d0) SHA1(bfb8b25c5f9b5097fd4314f16b6150d966eabcc7))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0078a000, 0x00008784, CRC(def66c5e) SHA1(36e58427afb05563cd2117c9cfbf251f54d399a9))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00793000, 0x00008784, CRC(62966ca9) SHA1(d2c0491d09572175b69080cdfbb3cefb9f3b6641))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x0079c000, 0x00011a12, CRC(7d9c0929) SHA1(ee6586efb444ebc25531654b7a9da2e23fa0f5d6))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x007ae000, 0x000092c8, CRC(8ada91a5) SHA1(662b4c3de228bda59bdb7c022063970d79a5f4bf))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x007b8000, 0x0000a950, CRC(94a55e1b) SHA1(7a87fe8ba8c5fd2bcdb480bd018cdcdede9b1f05))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x007c3000, 0x00009e0c, CRC(d74d58df) SHA1(5ee460ec08ec8ea75a499a3a1ee3314e92f09fef))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x007cd000, 0x0000cb29, CRC(9f2f703a) SHA1(4daf33c439d08e4045cf887e033a2ae0388d0fc3))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x007da000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x007fb000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x00927000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00a8e000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00a91000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00aae000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00b19000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00b2f000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00b36000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00b53000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00b66000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00b6a000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00b7d000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00bc9000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00c42000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00ca0000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00d93000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00dbb000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00dec000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00e04000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00e09000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00e41000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00f07000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00f08000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00f0c000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEF(venom, 107h, "Venom (Limited Edition 1.07.0)", 2023, "Stern", spike2_projector, 0)

/*-------------------------------------------------------------------
/ Venom (Stern, 2023) - Pro
/ Its own program and conagent (folder venom_pro; it calls itself VENOM PRO); the other 42 ROMs
/ and the kernel are the Premium/LE's. The LE's cabinet numbers, boards (1, 8, 9), Carnage, lamps
/ to 263 and its second display (800x480 on the HDMI output: PinMAME display 1), without the
/ moving 180 scoop (coil 22; SCOOP MOTOR 84, 85, 87; 180 SCOOP MADE 65), the right up ramp (23;
/ R RAMP MADE OPTO 66), the up post (24), the loop diverter (21; LOOP HOLE ENTRANCE OPTO 80) and the
/ Doppelganger toy (coil 9; DOWN 3 BANK 47-49; lamps 192-198); its own DOPPELGANGER FLASH (257).
/ The topper (12) is fitted as the LE's.
/ Six balls. The set is named as upstream's are: a Limited Edition with h (venom_107h), the Pro
/ without. 4.6 GB in 978 files, 44 of them ROMs: venom_107/ or a zip, with boot/zImage
/-------------------------------------------------------------------*/
SPIKE2_INIT_HDMI800(venom_107, "venom_pro", 488, FLIP_L, SPIKE2_SWITCHES(9, 10, 11, 12, 0, 0, 0, 0, 106, 107, 108, 109, 111, 114), SPIKE2_BOARD(7) | SPIKE2_BOARD(12))
ROM_START(venom_107)
  ROM_REGION(0x00f02000, REGION_USER1, 0)
    ROM_LOAD("coil4_lednode-LPC1313-1_33_0.hex", 0x00000000, 0x00010ec1, CRC(d445be6b) SHA1(93ca471baf35a4064abe9c82f35602f4a3331002))
    ROM_LOAD("coil4node-LPC1112_101-1_33_0.hex", 0x00011000, 0x00008784, CRC(beb41026) SHA1(97e55411ff878b36739aa2a46c4a679669c46d31))
    ROM_LOAD("coil4node-LPC1112_201-1_33_0.hex", 0x0001a000, 0x00008784, CRC(9d3a88d0) SHA1(28697da8c96714aef3c966bd81cb3e2126cd6bde))
    ROM_LOAD("coil4node-LPC1313-1_33_0.hex", 0x00023000, 0x00010ec1, CRC(bb88f81d) SHA1(72a9e471d102b5344434daa859195780e3b1e11d))
    ROM_LOAD("conagent", 0x00034000, 0x0003cd88, CRC(60794863) SHA1(19434750aa7be9f6e09cb7d0f0fd5e98dff14ea0))
    ROM_LOAD("game", 0x00071000, 0x006d19f4, CRC(05056d86) SHA1(0b30d5808ed71f598820fe9fdd41cf8409ea456d))
    ROM_LOAD("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00743000, 0x00009e0c, CRC(3b8605b9) SHA1(26062bc32cee25294be80cef91839400ad17eadf))
    ROM_LOAD("hdminode-LPC1313-1_33_0.hex", 0x0074d000, 0x000092c8, CRC(f04a3f5f) SHA1(614831bcfee533ff72accba01e2a0c9480aef258))
    ROM_LOAD("lcdnode-LPC1113_302-1_33_0.hex", 0x00757000, 0x0000bfe5, CRC(a93fa794) SHA1(030587ad1c2a87f3d7959ac858dea0d71f6a1b54))
    ROM_LOAD("magsensornode-LPC812-1_33_0.hex", 0x00763000, 0x00008784, CRC(e96eea21) SHA1(7d066b0ea0062411e9621c2d98aa77610b814b6c))
    ROM_LOAD("node4-LPC1124_303-1_33_0.hex", 0x0076c000, 0x00009e0c, CRC(d1f06fc0) SHA1(8b0726e0b09f6bc47d503a30f503d31bc2ca66ac))
    ROM_LOAD("node4-LPC812-1_33_0.hex", 0x00776000, 0x00008784, CRC(85fc28d0) SHA1(bfb8b25c5f9b5097fd4314f16b6150d966eabcc7))
    ROM_LOAD("pinnode-LPC1112_101-1_33_0.hex", 0x0077f000, 0x00008784, CRC(def66c5e) SHA1(36e58427afb05563cd2117c9cfbf251f54d399a9))
    ROM_LOAD("pinnode-LPC1112_201-1_33_0.hex", 0x00788000, 0x00008784, CRC(62966ca9) SHA1(d2c0491d09572175b69080cdfbb3cefb9f3b6641))
    ROM_LOAD("pinnode-LPC1313-1_33_0.hex", 0x00791000, 0x00011a12, CRC(7d9c0929) SHA1(ee6586efb444ebc25531654b7a9da2e23fa0f5d6))
    ROM_LOAD("tmc2590node-LPC1313-1_33_0.hex", 0x007a3000, 0x000092c8, CRC(8ada91a5) SHA1(662b4c3de228bda59bdb7c022063970d79a5f4bf))
    ROM_LOAD("tmc5041node-LPC1313-1_33_0.hex", 0x007ad000, 0x0000a950, CRC(94a55e1b) SHA1(7a87fe8ba8c5fd2bcdb480bd018cdcdede9b1f05))
    ROM_LOAD("ws2812node-LPC1313-1_33_0.hex", 0x007b8000, 0x00009e0c, CRC(d74d58df) SHA1(5ee460ec08ec8ea75a499a3a1ee3314e92f09fef))
    ROM_LOAD("ws2812pinnode-LPC1313-1_33_0.hex", 0x007c2000, 0x0000cb29, CRC(9f2f703a) SHA1(4daf33c439d08e4045cf887e033a2ae0388d0fc3))
    ROM_LOAD("root/lib/ld-linux.so.3", 0x007cf000, 0x00020cf8, CRC(eefb6171) SHA1(f239de5ac7d7506b7d07f225e20be040215dd120))
    ROM_LOAD("root/lib/libc.so.6", 0x007f0000, 0x0012b650, CRC(65b9748b) SHA1(fcfd0a5e93137697916f5e9c9c89b54a97399f24))
    ROM_LOAD("root/lib/libcrypto.so.1.0.0", 0x0091c000, 0x00166778, CRC(6726d24c) SHA1(e6bf3d18c34b92d78458891fae2efb2fa843953d))
    ROM_LOAD("root/lib/libdl.so.2", 0x00a83000, 0x000025f4, CRC(220642d5) SHA1(49d48a8afb611b0582242d088555b681735a2f6f))
    ROM_LOAD("root/lib/libgcc_s.so.1", 0x00a86000, 0x0001c424, CRC(ed1c5232) SHA1(d4839761639ced035bb5e1d70fc02259c34d7f91))
    ROM_LOAD("root/lib/libm.so.6", 0x00aa3000, 0x0006a5ec, CRC(50fb4f73) SHA1(d31ed70183725d86f624f8f35341752227577c55))
    ROM_LOAD("root/lib/libpthread.so.0", 0x00b0e000, 0x000159ec, CRC(2e4e29a2) SHA1(763af58e843053a36ad67cece3ec15668f6cd620))
    ROM_LOAD("root/lib/librt.so.1", 0x00b24000, 0x000067b8, CRC(c7134f97) SHA1(c1d5328f308373d28a0f62030988e6332a3c421c))
    ROM_LOAD("root/lib/libtinfo.so.5", 0x00b2b000, 0x0001ca7c, CRC(24888a30) SHA1(4dedd5c2c8f127e250ce4cbe70130d2734af1833))
    ROM_LOAD("root/lib/libusb-1.0.so.0", 0x00b48000, 0x00012cfc, CRC(8d94f559) SHA1(0106eb93cfad4af70930abb5f840d552d9548605))
    ROM_LOAD("root/lib/libuuid.so.1", 0x00b5b000, 0x00003088, CRC(e64da102) SHA1(427c68bd9198b4739f74301518719255110ef1f8))
    ROM_LOAD("root/lib/libz.so.1", 0x00b5f000, 0x00012300, CRC(01731f1e) SHA1(817abb5426140067d7aae3d37f481213d3d4a2fb))
    ROM_LOAD("root/usr/lib/libcurl.so.4", 0x00b72000, 0x0004be4c, CRC(20ef0bff) SHA1(0e6a6bfb4e4b1b7b06977718c68026b1112c7806))
    ROM_LOAD("root/usr/lib/libfreetype.so.6", 0x00bbe000, 0x000788b0, CRC(32c27fd1) SHA1(d9b9c3eadec666157bd0ee7b3b7b597ba21ca0ed))
    ROM_LOAD("root/usr/lib/libgmp.so.10", 0x00c37000, 0x0005ddf4, CRC(fb1b4a1e) SHA1(39450fd2d9a90baf444a77ff4f178e8a6045dfa0))
    ROM_LOAD("root/usr/lib/libgnutls.so.28", 0x00c95000, 0x000f255c, CRC(206a0e0f) SHA1(eeacfa686a1654ab89916542853bcce6e3dc17aa))
    ROM_LOAD("root/usr/lib/libhogweed.so.2", 0x00d88000, 0x00027b74, CRC(bb4c89e1) SHA1(49d2138061becfe2fd0d749a53ee1ece61dea848))
    ROM_LOAD("root/usr/lib/libnettle.so.4", 0x00db0000, 0x00030048, CRC(66c8263f) SHA1(919c96a852a687f5e5a08e0522b2b58167815af8))
    ROM_LOAD("root/usr/lib/libnl-3.so.200", 0x00de1000, 0x0001727c, CRC(72a5dba9) SHA1(ed1cf04ceb50b2a5648ceba713a2ba1a59794e39))
    ROM_LOAD("root/usr/lib/libnl-genl-3.so.200", 0x00df9000, 0x00004088, CRC(287fce82) SHA1(82094e953785fcf930b390e0597c5bbc24c1c224))
    ROM_LOAD("root/usr/lib/libreadline.so.6", 0x00dfe000, 0x00037280, CRC(70c67cab) SHA1(c8cbf0ca9c153699d493650dee9e5de832e3a5cc))
    ROM_LOAD("root/usr/lib/libstdc++.so.6", 0x00e36000, 0x000c59bc, CRC(9990486b) SHA1(432a139ceff20c5a559127e3a9cb059c023a0581))
    ROM_LOAD("root/etc/fstab", 0x00efc000, 0x00000785, CRC(e4c4be6b) SHA1(51494b53df11e6ef6d33b8bbdde2d69e0d670d37))
    ROM_LOAD("root/etc/ld.so.cache", 0x00efd000, 0x00003cc9, CRC(f1959a7a) SHA1(cb3dee0ed877a7f07bb23fbc643178f84944a0ac))
    ROM_LOAD("root/usr/local/spike/VERSION.txt", 0x00f01000, 0x0000000d, CRC(f9241edf) SHA1(1aaf8a4af31dcf9d588ace63b04968f4f3bb0006))
ROM_END
CORE_GAMEDEFNV(venom_107, "Venom (Pro 1.07.0)", 2023, "Stern", spike2_projector, 0)

#endif /* HAS_SPIKE2 */
