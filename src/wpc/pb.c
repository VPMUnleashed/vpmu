// license:BSD-3-Clause

/************************************************************************************************
  Pinball Brothers - Alien and Queen, the PC games on Pinball Brothers' own I/O boards

  The game is two programs on a PC in the cabinet (a Buildroot Linux system): pinprog, the rules, the sound
  and the playfield, and vidprog, its screens (Alien two, Queen one), which pinprog drives over 127.0.0.1. pinprog reaches the
  playfield through seven PIC32 I/O boards behind two USB serial lines (ttyACM0, its commands and their
  answers; ttyUSB0, switch notifications). src/pb runs pinprog as the maker ships it, under VPMU's ELF host
  (elf_host.exe, beside this library), with the machine's own libraries from the set, and models the boards
  (src/pb/pb_board.h), each serial line a link to it; this driver connects the boards to PinMAME.

  A set is <set>.zip on PinMAME's ROM path, or a folder <set>/ of the user's own: the machine's root
  filesystem as game/root/ (its /game/alien or /game/queen, /lib, /usr...). What the game writes goes in PinMAME's
  nvram/<set>/files by its path, the host's log and temporary files in nvram/<set>/vpmu.

  PinMAME numbers:
    switches 0-95     the boards' switches by the game's numbers, closed as they are (the boards report no
                      switch inverted). The flipper buttons (each title's own, pb_tGameData) and the numbers
                      88-95 trade places, as P-ROC's do: the buttons sit in PinMAME's flipper column, so the
                      flipper keys reach them. The EOS switches close once their flipper's coil has been on for
                      its stroke and open when it drops: the lower ones' the core's (core_updateSw), the upper
                      ones' this driver's (pb_sync_upper_eos), by the same rule; a table's sets of them are undone
    solenoids 1-32    coils 0-31, as coil + 1; their strength (0-1) as the boards drive it: a pull, then its
                      hold, as the game set them. A pulse shows for 40 ms at least (pb_sync_coils)
    solenoid 33       GAME ON, as SAM's and Spike's: on while the game has play on, which is when the boards
                      fire the flippers, slings and jets themselves, from their switches
    solenoids 45-48   the lower flippers' coils, as the core has them (core_getAllSol): the upper flippers'
                      are only their coils (Alien: 6, 17; Queen: 6) - the core's upper flipper solenoids, 33-36, are GAME
                      ON for this generation, and so are its upper flipper bits (CORE_URFLIPSOLBITS holds 0x10)
    solenoids 51-78   the GPIO outputs 0-27, as GPIO + 51 (Alien: 6-8 the tongue's stepper - enable, direction,
                      step; 16-23 its flashers: L RAMP TOP 16, L RAMP MID 17, MINI-BEACON 18-20, L RAMP BOT 21,
                      R RAMP BOT 22, R ORBIT 23; 0, 3, 4 and 10-15 its other GPIO lamps)
    lamps 1-n         the RGB LEDs' channels, as Spooky's: LED k is lamps 3k + 1 (red), 3k + 2 (green), 3k + 3
                      (blue), each 0-1
    mech 0-15         the servos: the position the game last set (-1: never)
    mech 16-19        the steppers the boards model with their mechanisms (Alien: 16, the xeno head's tongue),
                      steps from the in stop (0 when none); the switch a mechanism closes (Alien's TONGUE MICRO,
                      switch 0) is the boards': PinMAME shows it as they have it and a table's sets of it are ignored

  Heighway Pinball's Alien (2017), whose rights Pinball Brothers took over, is the same pair of programs on other
  boards: four, a USB serial line each, that speak text (src/pb/pb_heighway.h) and fire nothing themselves - the
  game fires its flippers, slings and jets from the switches it hears of. The numbers above hold, with these
  differences:
    switches 0-95     its optos (the trough's, the drop targets') read closed with nothing there: here such a switch
                      is on when the ball or the target's drop makes it, and the driver turns it over for the boards
    solenoid 33       on once the boards' coils have their power (the game keeps it on)
    solenoids 51-66   the outputs: 51-58 board 0's (the xenomorph: 51, 52 its jaw, 54-56 its tongue's motor), 59-66
                      board 3's lamps (59 START, 60 BUY-IN, 61 LAUNCH, 62 AUX LAUNCH, 63 COIN DOOR)
    lamps 1-600       the LEDs by the game's light numbers 0-199
    mech 16           the tongue
************************************************************************************************/

#include "driver.h"
#include "core.h"
#include "cpuintrf.h"
#include "usrintrf.h"
#include "pb.h"
#include "../pb/pb_public.h"
#include <stdio.h>
#include <string.h>

#if HAS_PB

#define PB_CPU_HZ        1000000
#define PB_IO_HZ         1000   /* the boards' I/O every millisecond */
#define PB_SWITCHES      128    /* PinMAME's matrix entries; the boards have 0-95 */
#define PB_BOARDSWITCHES 96
#define PB_COILS         32
#define PB_GAMEONSOL     33
#define PB_GAMEONBIT     0x10   /* its bit in solenoids2, where the core takes SAM's */
#define PB_FIRSTGPIOSOL  CORE_FIRSTCUSTSOL /* 51 */
#define PB_GPIOS         28     /* the game's GPIOs 0-27 (Alien's lamp writer takes 0x1b at most) */
#if PB_FIRSTGPIOSOL - 1 + PB_GPIOS > CORE_MODOUT_SOL_MAX
#error the GPIOs' solenoids do not fit below CORE_MODOUT_SOL_MAX
#endif
#define PB_SERVOS        16
#define PB_STEPPERS      4      /* mech 16-19 */
#define PB_COILSHOW_MS   40.0   /* the least time a pulse shows to a table (pb_sync_coils) */
#define PB_EOS_STROKE_MS (CORE_FLIPSTROKETIME * 1000.0 / 60.0) /* a flipper's stroke, as the core's EOS has it (2 frames) */
#define PB_WIDTH         1366   /* the primary screen: the backbox LCD, display 0 */
#define PB_HEIGHT        768
#define PB_WIDTH2        800    /* the playfield's screen, display 1 (below the backbox's in PinMAME's picture) */
#define PB_HEIGHT2       480

/* A title's switch numbers PinMAME's keys reach, and its flippers' coils */
typedef struct {
  int flip[8];      /* left button, right button, left EOS, right EOS, then the same for the upper flippers (-1: none) */
  int flipCoil[4];  /* lower left, lower right, upper left, upper right (-1: none) */
  int coin, start, launch, tilt;
  int menu[4];      /* the service buttons: escape, down, up, enter */
} pb_tSwitches;

typedef struct {
  core_tGameData core;
  const char *start;     /* the programs as the cabinet starts them, with their environment, " ; " between (pb_public.h) */
  const char *screens;   /* the program's windows the host takes frames of; NULL: none */
  pb_tSwitches sw;
  const pb_rule *rules;  /* the switches the boards fire coils from, a sw of -1 ends */
  const pb_stepper *steppers; /* the boards' steppers and their mechanisms, a travel of 0 ends; NULL: none */
  int leds;              /* its RGB LEDs: 0 to leds - 1 */
  int boards;            /* whose boards: PB_BOARDS_ (pb_public.h) */
  const int *optos;      /* switches that read closed at rest, -1 ends; NULL: none */
  int door;              /* the coin door's switch, closed from the start (0: none) */
  int firmware;          /* the version PB's boards report, major << 8 | minor (0: 0.72, all Alien asks for) */
} pb_tGameData;

static const pb_tGameData *pb_game(void) { return (const pb_tGameData *)core_gameData; }

static struct {
  int running, warned;
  UINT8 swState[PB_SWITCHES];
  UINT32 swSeen[PB_SWITCHES];
  UINT8 swAgain[PB_SWITCHES];
  UINT8 opto[PB_SWITCHES];
  int mech[PB_SERVOS + PB_STEPPERS];
  UINT32 coilPulses[PB_COILS];
  UINT8 coilWasOn[PB_COILS];
  UINT8 coilLevel[PB_COILS];         /* the level PinMAME shows (0-100): the boards', a pulse held on */
  double coilShowUntil[PB_COILS];
  UINT8 gpio[PB_GPIOS];
  double eosSince[2];                /* when the upper flippers' coils came on, -1 off (pb_sync_upper_eos) */
  unsigned frames;
  cycles_t ioCycles, frameCycles;   /* the time this driver's own work took, since the last log line */
  double loggedAt;                  /* emulated ms of the last log line */
  int lcdShown, lcdShown2;
} locals;

#ifdef LIBPINMAME
extern void libpinmame_log_info(const char *format, ...);
static void pb_log(const char *line) { libpinmame_log_info("Pinball Brothers: %s", line); }
#else
static void pb_log(const char *line) { logerror("Pinball Brothers: %s\n", line); }
#endif

static double pb_now(void) { return timer_get_time() * 1000.0; }

/*-------------------------------------------------
/  the CPU: the clock for the boards' I/O
/-------------------------------------------------*/
int pbcpu_ICount;

void pbcpu_init(void) {}
void pbcpu_reset(void *param) { (void)param; }
void pbcpu_exit(void) {}

int pbcpu_execute(int cycles)
{
  pbcpu_ICount = 0;
  return cycles;
}

/* cpuintrf_init_cpu() refuses a CPU without a context, though this one has none */
unsigned pbcpu_get_context(void *dst) { (void)dst; return sizeof(void *); }
void pbcpu_set_context(void *src) { (void)src; }
unsigned pbcpu_get_reg(int regnum) { (void)regnum; return 0; }
void pbcpu_set_reg(int regnum, unsigned val) { (void)regnum; (void)val; }
void pbcpu_set_irq_line(int irqline, int state) { (void)irqline; (void)state; }
void pbcpu_set_irq_callback(int (*callback)(int irqline)) { (void)callback; }

const char *pbcpu_info(void *context, int regnum)
{
  (void)context;
  switch (regnum) {
  case CPU_INFO_NAME: return "Pinball Brothers";
  case CPU_INFO_FAMILY: return "PC (the game's own process)";
  case CPU_INFO_VERSION: return "1.0";
  case CPU_INFO_FILE: return __FILE__;
  case CPU_INFO_CREDITS: return "the I/O boards' model";
  }
  return "";
}

unsigned pbcpu_dasm(char *buffer, unsigned pc) { (void)pc; strcpy(buffer, "???"); return 4; }

static MEMORY_READ32_START(pb_readmem)
  { 0x00000000, 0x00000003, MRA32_NOP },
MEMORY_END

static MEMORY_WRITE32_START(pb_writemem)
  { 0x00000000, 0x00000003, MWA32_NOP },
MEMORY_END

/*-------------------------------------------------
/  switch numbers <-> PinMAME's matrix (16 columns of 8)
/    0-127 matrix entries 0-127, except that the title's flipper switches and the numbers 88-95 trade
/          places (as P-ROC's): the flipper switches go to column 11, PinMAME's flipper column
/-------------------------------------------------*/
static int pb_flipSlot(int k)
{
  static const int slot[8] = { 3, 1, 2, 0, 7, 5, 6, 4 }; /* entry 88 + k holds flip[slot[k]] */
  return pb_game()->sw.flip[slot[k]];
}

/* one trade after the other: a title's flipper switch may itself be one of 88-95 (Heighway's right buttons) */
static UINT8 pb_toMatrix[PB_SWITCHES], pb_toSwitch[PB_SWITCHES];
static void pb_swaps(void)
{
  static const pb_tGameData *made = NULL;
  int k, m;
  if (made == pb_game()) return;
  made = pb_game();
  for (m = 0; m < PB_SWITCHES; m++) pb_toMatrix[m] = pb_toSwitch[m] = (UINT8)m;
  for (k = 0; k < 8; k++) {
    const int flip = pb_flipSlot(k), there = pb_toSwitch[88 + k];
    int from;
    if (flip < 0) continue;
    from = pb_toMatrix[flip];
    pb_toSwitch[88 + k] = (UINT8)flip; pb_toMatrix[flip] = (UINT8)(88 + k);
    pb_toSwitch[from] = (UINT8)there; pb_toMatrix[there] = (UINT8)from;
  }
}

static int pb_sw2m(int no) { pb_swaps(); return no >= 0 && no < PB_SWITCHES ? pb_toMatrix[no] : 127; }
static int pb_m2sw(int col, int row) { const int m = col * 8 + row; pb_swaps(); return m < PB_SWITCHES ? pb_toSwitch[m] : -1; }

/* lamp n <-> matrix entry n - 1; the core passes and expects matrix columns counted from 1 */
static int pb_lamp2m(int no) { return no + 7; }
static int pb_m2lamp(int col, int row) { return (col - 1) * 8 + row + 1; }

/*-------------------------------------------------
/  the cabinet keys
/-------------------------------------------------*/
#define PB_COMPORTS \
  PORT_START /* 2: CORE_COREINPORT */ \
    COREPORT_BITDEF(  0x0001, IPT_COIN1,        IP_KEY_DEFAULT) \
    COREPORT_BITDEF(  0x0002, IPT_START1,       IP_KEY_DEFAULT) \
    COREPORT_BIT(     0x0004, "Launch",         KEYCODE_ENTER) \
    COREPORT_BIT(     0x0008, "Tilt",           KEYCODE_INSERT) \
    COREPORT_BIT(     0x0010, "Service Escape", KEYCODE_7) \
    COREPORT_BIT(     0x0020, "Service Down",   KEYCODE_8) \
    COREPORT_BIT(     0x0040, "Service Up",     KEYCODE_9) \
    COREPORT_BIT(     0x0080, "Service Enter",  KEYCODE_0)

static SWITCH_UPDATE(pb)
{
  const pb_tSwitches *sw = &pb_game()->sw;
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
/* A table sets switches from its own thread, and VPX runs a frame's physics in a burst: a fast ball through
   a trigger closes and opens it within a fraction of a millisecond, between two looks here. The core counts
   each change, so such a closure still reaches the boards - closed, then open (as P-ROC's) */
static volatile UINT32 pb_swChanges[PB_SWITCHES];

static void pb_swChanged(int m)
{
  if (m >= 0 && m < PB_SWITCHES) pb_swChanges[m]++;
}

static void pb_board_switch(int i, int closed, double now)
{
  if (i < PB_BOARDSWITCHES) pb_pinmame_set_switch(i, closed != locals.opto[i], now);
}

static void pb_sync_switches(double now)
{
  int i;
  for (i = 0; i < PB_BOARDSWITCHES; i++) {
    /* the count, then the level. core_setSw clears the bit, sets the level and only then counts, so a level
       that disagrees with the count's parity is a change half made: it waits for the next look */
    const UINT32 changes = pb_swChanges[pb_sw2m(i) & 127];
    const UINT8 closed = core_getSw(i) ? 1 : 0;
    const int moved = closed != locals.swState[i];
    if (moved != (int)((changes - locals.swSeen[i]) & 1) && !locals.swAgain[i]) {
      locals.swAgain[i] = 1;
      continue;
    }
    locals.swAgain[i] = 0;
    if (moved) {
      locals.swState[i] = closed;
      pb_board_switch(i, closed, now);
    } else if (changes != locals.swSeen[i]) { /* changed and changed back since the last look */
      pb_board_switch(i, !closed, now);
      pb_board_switch(i, closed, now);
    }
    locals.swSeen[i] = changes;
  }
}

/* PinMAME runs a video frame of emulated time (16.7 ms) in one burst, then waits for real time to catch up. The
   game's commands arrive during the wait and are taken at the start of the next burst, so a pulse shorter than a
   frame (a sling's 10 ms) goes on and off within one burst, and a table, which reads the coils in real time,
   almost never sees it. So a pulse shows for PB_COILSHOW_MS of emulated time at least (as P-ROC's). The boards,
   and so the game, keep the real timing */
static void pb_sync_coils(double now)
{
  const pb_tSwitches *sw = &pb_game()->sw;
  UINT32 sols = 0, sols2;
  int i, k, gameOn;
  for (i = 0; i < PB_COILS; i++) {
    const unsigned level = pb_pinmame_coil(i, now);
    if (level && !locals.coilWasOn[i]) {
      locals.coilPulses[i]++;
      locals.coilShowUntil[i] = now + PB_COILSHOW_MS;
    }
    locals.coilWasOn[i] = level != 0;
    if (level) locals.coilLevel[i] = (UINT8)(level > 100 ? 100 : level);
    else if (now >= locals.coilShowUntil[i]) locals.coilLevel[i] = 0;
    coreGlobals.physicOutputState[CORE_MODOUT_SOL0 + i].value = locals.coilLevel[i] / 100.0f;
    if (locals.coilLevel[i]) sols |= CORE_SOLBIT(i + 1);
  }
  coreGlobals.solenoids = coreGlobals.pulsedSolState = sols;
  for (i = 0; i < PB_GPIOS; i++) {
    locals.gpio[i] = (UINT8)pb_pinmame_gpio(i, now);
    coreGlobals.physicOutputState[CORE_MODOUT_SOL0 + PB_FIRSTGPIOSOL - 1 + i].value = locals.gpio[i] ? 1.0f : 0.0f;
  }
  /* the lower flippers in the core's flipper bits (its solenoids 45-48 and their EOS); never the upper ones': they
     share the GAME ON bit (pb.c's header) */
  /* written once, below: a table reads it from its own thread at any time, and bits cleared here to be set again a
     moment later would show it GAME ON and a held flipper going off and on */
  sols2 = coreGlobals.solenoids2 & ~(UINT32)(CORE_LLFLIPSOLBITS | CORE_LRFLIPSOLBITS | CORE_ULFLIPSOLBITS | CORE_URFLIPSOLBITS | PB_GAMEONBIT);
  {
    static const UINT32 bits[2] = { CORE_LLFLIPSOLBITS, CORE_LRFLIPSOLBITS };
    for (k = 0; k < 2; k++)
      if (sw->flipCoil[k] >= 0 && pb_pinmame_coil(sw->flipCoil[k], now)) sols2 |= bits[k];
  }
  /* GAME ON: while the game has play on, the boards fire the flippers, slings and jets from their switches */
  gameOn = pb_pinmame_play();
  if (gameOn) sols2 |= PB_GAMEONBIT;
  coreGlobals.solenoids2 = sols2;
  coreGlobals.physicOutputState[CORE_MODOUT_SOL0 + PB_GAMEONSOL - 1].value = gameOn ? 1.0f : 0.0f;
}

/* The upper flippers' EOS switches, as the core does the lower ones' (core_updateSw): closed once the flipper's
   coil has been on for its stroke, open when it drops. The core cannot do these here: for this generation it reads
   its upper flipper solenoids as GAME ON (core_getSol), so it would hold them closed all through a game */
static void pb_sync_upper_eos(double now)
{
  const pb_tSwitches *sw = &pb_game()->sw;
  int k;
  for (k = 0; k < 2; k++) {
    const int coil = sw->flipCoil[2 + k], eos = sw->flip[6 + k];
    int closed;
    if (coil < 0 || eos < 0) continue;
    if (!pb_pinmame_coil(coil, now)) locals.eosSince[k] = -1.0;
    else if (locals.eosSince[k] < 0) locals.eosSince[k] = now;
    closed = locals.eosSince[k] >= 0 && now - locals.eosSince[k] >= PB_EOS_STROKE_MS;
    if ((core_getSw(eos) ? 1 : 0) != closed) core_setSw(eos, closed);
  }
}

/* a switch a stepper's mechanism closes is the boards': PinMAME shows it as they have it */
static void pb_sync_mech_switches(void)
{
  int s;
  for (s = 0; s < PB_STEPPERS; s++) {
    const int sw = pb_pinmame_stepper_switch(s);
    int closed;
    if (sw < 0 || sw >= PB_BOARDSWITCHES) continue;
    closed = pb_pinmame_switch(sw);
    if ((core_getSw(sw) ? 1 : 0) != closed) core_setSw(sw, closed);
    locals.swState[sw] = (UINT8)closed;
    locals.swSeen[sw] = pb_swChanges[pb_sw2m(sw) & 127];
    locals.swAgain[sw] = 0;
  }
}

static INTERRUPT_GEN(pb_io)
{
  if (locals.running) {
    const cycles_t at = osd_cycles();
    const double now = pb_now();
    pb_sync_switches(now);
    pb_pinmame_pump(now);
    pb_sync_mech_switches();
    pb_sync_coils(now);
    pb_sync_upper_eos(now);
    locals.ioCycles += osd_cycles() - at;
  }
}

/* the RGB LEDs' channels, 3 lamps an LED (as Spooky's) */
static void pb_fill_lamps(UINT8 *matrix)
{
  int k, c;
  for (k = 0; k < pb_game()->leds; k++) {
    unsigned char rgb[3];
    pb_pinmame_led(k, rgb);
    for (c = 0; c < 3; c++) {
      const int lamp = 3 * k + c;
      if (lamp >= coreGlobals.nLamps) return;
      coreGlobals.physicOutputState[CORE_MODOUT_LAMP0 + lamp].value = rgb[c] / 255.0f;
      if (rgb[c]) matrix[lamp / 8] |= 1 << (lamp % 8);
    }
  }
}

static void pb_sync_lamps(void)
{
  UINT8 matrix[CORE_MAXLAMPCOL];
  int i;
  memset(matrix, 0, sizeof(matrix));
  pb_fill_lamps(matrix);
  /* each column written once: a table reads them from its own thread, and must not see lit lamps go off in between */
  for (i = 0; i < CORE_MAXLAMPCOL; i++) coreGlobals.lampMatrix[i] = matrix[i];
}

static INTERRUPT_GEN(pb_vblank)
{
  char reason[256];
  int i;
  if (locals.running) {
    const cycles_t at = osd_cycles();
    pb_sync_lamps();
    for (i = 0; i < PB_SERVOS; i++) locals.mech[i] = pb_pinmame_servo(i);
    for (i = 0; i < PB_STEPPERS; i++) locals.mech[PB_SERVOS + i] = pb_pinmame_stepper(i) < 0 ? 0 : pb_pinmame_stepper(i);
    /* the log: how the first minute goes, then once a minute */
    locals.frames++;
    if (locals.frames == 60 || locals.frames == 300 || locals.frames == 900 || locals.frames == 1800 || locals.frames % 3600 == 0) {
      char line[1000], counters[700], tally[300];
      int k, at = 0;
      pb_pinmame_counters(counters, sizeof(counters));
      snprintf(line, sizeof(line), "%u frames run: %s", locals.frames, counters);
      pb_log(line);
      {
        /* what this driver's own work costs: ms of each emulated second, the boards' I/O and the frames' lamps */
        const double span = (pb_now() - locals.loggedAt) / 1000.0, hz = (double)osd_cycles_per_second();
        snprintf(line, sizeof(line), "its own work: the I/O %.2f ms, the frames %.2f ms a second",
          span > 0 ? locals.ioCycles * 1000.0 / hz / span : 0.0, span > 0 ? locals.frameCycles * 1000.0 / hz / span : 0.0);
        pb_log(line);
        locals.ioCycles = locals.frameCycles = 0;
        locals.loggedAt = pb_now();
      }
      tally[0] = 0;
      for (k = 0; k < PB_COILS && at < (int)sizeof(tally) - 16; k++)
        if (locals.coilPulses[k]) {
          at += snprintf(tally + at, sizeof(tally) - at, "%s%dx%u", at ? " " : "", k, (unsigned)locals.coilPulses[k]);
          locals.coilPulses[k] = 0;
        }
      snprintf(line, sizeof(line), "coils on since the last line (coil x times): %s", at ? tally : "none");
      pb_log(line);
    }
    if (locals.frames % 60 == 1 && pb_pinmame_preparing(reason, sizeof(reason)) >= 0)
      usrintf_showmessage_secs(2, "Pinball Brothers: %s", reason);
    if (!locals.warned && !pb_pinmame_running(reason, sizeof(reason))) {
      locals.warned = 1;
      usrintf_showmessage_secs(30, "Pinball Brothers: %s", reason);
      pb_log(reason);
    }
    locals.frameCycles += osd_cycles() - at;
  }
  core_updateSw(0); /* the flippers are the boards' own (FLIP_SOL) */
}

/* what the vblank took of it this frame: the host (a VPX table's GetMech) asks from its own thread */
static int pb_getMech(int mechNo) { return mechNo >= 0 && mechNo < PB_SERVOS + PB_STEPPERS ? locals.mech[mechNo] : 0; }

/* the solenoids PinMAME numbers 51 on: the GPIO outputs */
static int pb_getSol(int solNo)
{
  if (solNo < PB_FIRSTGPIOSOL || solNo >= PB_FIRSTGPIOSOL + PB_GPIOS) return 0;
  return locals.gpio[solNo - PB_FIRSTGPIOSOL];
}

/*-------------------------------------------------
/  PinMAME's screen: the game's two screens, the backbox LCD (display 0, the primary) and the playfield's
/  screen below it (display 1), each as the host takes its window's frames (pb_pinmame_frame). Black until
/  the first: cleared once (the bitmap keeps it), as clearing the 1366x1248 screen every frame cost a third of PinMAME's time
/-------------------------------------------------*/
static void pb_draw(struct mame_bitmap *bitmap, int screen, int top, int w, int h, int *shown)
{
  int r = -1;
  if (bitmap->depth == 32 && bitmap->width >= w && bitmap->height >= top + h) {
    const int pitch = (int)(((UINT8 *)bitmap->line[1] - (UINT8 *)bitmap->line[0]) / 4);
    r = pb_pinmame_frame(screen, (unsigned int *)bitmap->line[top], pitch, w, h);
  }
  if (r > 0) *shown = 1;                         /* 1: the game's frames */
  else if (!*shown && bitmap->height >= top + h) {
    struct rectangle own = { 0, bitmap->width - 1, top, top + h - 1 };
    fillbitmap(bitmap, 0, &own);
    *shown = 2;                                  /* 2: black, until the first */
  }
}

static PINMAME_VIDEO_UPDATE(pb_video)
{
  (void)cliprect;
  pb_draw(bitmap, 0, 0, layout && layout->length ? layout->length : PB_WIDTH, layout && layout->start ? layout->start : PB_HEIGHT, &locals.lcdShown);
}

static PINMAME_VIDEO_UPDATE(pb_video2)
{
  (void)cliprect;
  pb_draw(bitmap, 1, layout ? layout->top : PB_HEIGHT, layout && layout->length ? layout->length : PB_WIDTH2,
    layout && layout->start ? layout->start : PB_HEIGHT2, &locals.lcdShown2);
}

static core_tLCDLayout pb_lcd[] = {
  {0, 0, PB_HEIGHT, PB_WIDTH, CORE_VIDEO, (genf *)pb_video, NULL},
  {PB_HEIGHT, 0, PB_HEIGHT2, PB_WIDTH2, CORE_VIDEO, (genf *)pb_video2, NULL},
  {0}
};

/* Heighway's Alien: a taller backbox screen */
#define HW_WIDTH  1280
#define HW_HEIGHT 800
static core_tLCDLayout hw_lcd[] = {
  {0, 0, HW_HEIGHT, HW_WIDTH, CORE_VIDEO, (genf *)pb_video, NULL},
  {HW_HEIGHT, 0, PB_HEIGHT2, PB_WIDTH2, CORE_VIDEO, (genf *)pb_video2, NULL},
  {0}
};

/* Queen: the backbox screen only */
#define QUEEN_WIDTH  1920
#define QUEEN_HEIGHT 1080
static core_tLCDLayout queen_lcd[] = {
  {0, 0, QUEEN_HEIGHT, QUEEN_WIDTH, CORE_VIDEO, (genf *)pb_video, NULL},
  {0}
};

/*-------------------------------------------------
/  the machine
/-------------------------------------------------*/
/* The set on PinMAME's ROM path, where PinMAME's loader finds its ROMs: the folder <set>/, and <set>.zip. The
   folder is named even when it is not there yet (as P-ROC's) */
static int pb_find_set(char *folder, int folder_size, char *zip, int zip_size)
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

/* a set whose version goes over another than its parent (a clone's parent is the game's first set) */
static const char *const pb_overs[][2] = { { "alien_414", "alien_411" }, { "queen_210", "queen_204" } };

static MACHINE_INIT(pb)
{
  static char set[1024], zip[1024], state[1024], older[2][1024];
  const pb_tGameData *g = pb_game();
  pb_start_info info;
  char error[256];
  int i;

  memset(&locals, 0, sizeof(locals));
  for (i = 0; i < PB_SERVOS; i++) locals.mech[i] = -1;
  locals.eosSince[0] = locals.eosSince[1] = -1.0;
  pb_pinmame_set_log(pb_log);
  if (!pb_find_set(set, sizeof(set), zip, sizeof(zip))) {
    usrintf_showmessage_secs(30, "Pinball Brothers: the set %s is not on the ROM path (a folder or a zip)", Machine->gamedrv->name);
    pb_log("the set is not on the ROM path (a folder or a zip)");
    return;
  }
  pb_log(set);
  if (zip[0]) pb_log(zip);
  /* what the game writes: a folder of its own in PinMAME's NVRAM folder */
  if (osd_get_full_path(FILETYPE_NVRAM, 0, Machine->gamedrv->name, state, sizeof(state))) state[0] = 0;
  /* an update keeps the machine's scores and settings: the version it goes over is the set's parent, or for an update of
     an update that one (pb_overs) and then the parent */
  older[0][0] = older[1][0] = 0;
  for (i = 0; i < (int)(sizeof(pb_overs) / sizeof(pb_overs[0])); i++)
    if (!strcmp(Machine->gamedrv->name, pb_overs[i][0])
      && osd_get_full_path(FILETYPE_NVRAM, 0, pb_overs[i][1], older[0], sizeof(older[0]))) older[0][0] = 0;
  if (Machine->gamedrv->clone_of && !(Machine->gamedrv->clone_of->flags & NOT_A_DRIVER)
    && osd_get_full_path(FILETYPE_NVRAM, 0, Machine->gamedrv->clone_of->name, older[1], sizeof(older[1]))) older[1][0] = 0;
  /* the core counts lamps in whole columns: the LEDs' channels. Past the core's last lamp output are its solenoids' */
  coreGlobals.nLamps = 8 * (CORE_CUSTLAMPCOL + core_gameData->hw.lampCol);
  if (coreGlobals.nLamps > CORE_MODOUT_LAMP_MAX) {
    coreGlobals.nLamps = CORE_MODOUT_LAMP_MAX;
    pb_log("the game has more LED channels than PinMAME has lamps (CORE_MAXLAMPCOL): the last LEDs stay dark");
  }
  coreGlobals.nSolenoids = PB_FIRSTGPIOSOL - 1 + PB_GPIOS;
  /* the boards only report levels, which the I/O writes as the outputs' values: no integrator */
  core_set_pwm_output_driver_value(CORE_MODOUT_LAMP0, coreGlobals.nLamps);
  core_set_pwm_output_driver_value(CORE_MODOUT_SOL0, coreGlobals.nSolenoids);
  for (i = 0; g->optos && g->optos[i] >= 0; i++) locals.opto[g->optos[i]] = 1;
  if (g->door) core_setSw(g->door, 1);
  /* what is closed at rest - the trough's balls - starts so in PinMAME's matrix too: a table sets it */
  for (i = 0; i < PB_BOARDSWITCHES; i++) {
    locals.swState[i] = core_getSw(i) ? 1 : 0;
    locals.swSeen[i] = pb_swChanges[pb_sw2m(i) & 127];
  }
  core_swChangedHook = pb_swChanged;

  memset(&info, 0, sizeof(info));
  info.set = set;
  info.zip = zip[0] ? zip : NULL;
  info.state = state[0] ? state : NULL;
  info.older = older[0][0] ? older[0] : NULL;
  info.older2 = older[1][0] ? older[1] : NULL;
  info.start = g->start;
  info.screens = g->screens;
  info.rules = g->rules;
  info.steppers = g->steppers;
  info.boards = g->boards;
  info.firmware = g->firmware;
  info.log_coils = 40;
  if (!pb_pinmame_start(&info, error, sizeof(error))) {
    usrintf_showmessage_secs(30, "Pinball Brothers: %s", error);
    pb_log(error);
    core_swChangedHook = NULL;
    return;
  }
  /* the boards' switches as PinMAME has them, before the game reads them all at its start */
  for (i = 0; i < PB_BOARDSWITCHES; i++) pb_board_switch(i, locals.swState[i], pb_now());
  locals.running = 1;
  pb_log("the machine runs");
}

static MACHINE_STOP(pb)
{
  locals.running = 0;
  core_swChangedHook = NULL;
  pb_pinmame_stop();
}

/*-------------------------------------------------
/  sound: pinprog's mix (SDL 1.2 into /dev/dsp, 44.1 kHz stereo), from VPMU's sound ring (pb_pinmame_sound)
/-------------------------------------------------*/
#define PB_AUDIO_RATE 44100
static int pb_stream = -1;

static void pb_snd_update(int num, INT16 **buffer, int length)
{
  (void)num;
  if (length <= 0) return;
  if (!pb_pinmame_sound(buffer[0], buffer[1], length)) {
    memset(buffer[0], 0, (size_t)length * sizeof(INT16));
    memset(buffer[1], 0, (size_t)length * sizeof(INT16));
  }
}

static int pb_sh_start(const struct MachineSound *msound)
{
  const char *names[] = { "PB Left", "PB Right" };
  const int vol[2] = { MIXER(100, MIXER_PAN_LEFT), MIXER(100, MIXER_PAN_RIGHT) };
  (void)msound;
  pb_stream = stream_init_multi(2, names, vol, PB_AUDIO_RATE, 0, pb_snd_update);
  return pb_stream < 0;
}

static void pb_sh_stop(void) { pb_stream = -1; }

static struct CustomSound_interface pb_sndInt = { pb_sh_start, pb_sh_stop, 0 };

MACHINE_DRIVER_START(pb)
  MDRV_IMPORT_FROM(PinMAME)
  MDRV_CORE_INIT_RESET_STOP(pb, NULL, pb)
  MDRV_CPU_ADD_TAG("mcpu", PB, PB_CPU_HZ)
  MDRV_CPU_MEMORY(pb_readmem, pb_writemem)
  MDRV_CPU_VBLANK_INT(pb_vblank, 1)
  MDRV_CPU_PERIODIC_INT(pb_io, PB_IO_HZ)
  MDRV_SWITCH_UPDATE(pb)
  MDRV_SWITCH_CONV(pb_sw2m, pb_m2sw)
  MDRV_LAMP_CONV(pb_lamp2m, pb_m2lamp)
  MDRV_SCREEN_SIZE(PB_WIDTH, PB_HEIGHT + PB_HEIGHT2)
  MDRV_VISIBLE_AREA(0, PB_WIDTH - 1, 0, PB_HEIGHT + PB_HEIGHT2 - 1)
  MDRV_VIDEO_ATTRIBUTES(VIDEO_TYPE_RASTER | VIDEO_RGB_DIRECT | VIDEO_NEEDS_6BITS_PER_GUN)   /* 32-bit colour, as the game's */
  MDRV_SOUND_ADD(CUSTOM, pb_sndInt)
  MDRV_SOUND_ATTRIBUTES(SOUND_SUPPORTS_STEREO)
MACHINE_DRIVER_END

MACHINE_DRIVER_START(pb_heighway)
  MDRV_IMPORT_FROM(pb)
  MDRV_SCREEN_SIZE(HW_WIDTH, HW_HEIGHT + PB_HEIGHT2)
  MDRV_VISIBLE_AREA(0, HW_WIDTH - 1, 0, HW_HEIGHT + PB_HEIGHT2 - 1)
MACHINE_DRIVER_END

MACHINE_DRIVER_START(pb_queen)
  MDRV_IMPORT_FROM(pb)
  MDRV_SCREEN_SIZE(QUEEN_WIDTH, QUEEN_HEIGHT)
  MDRV_VISIBLE_AREA(0, QUEEN_WIDTH - 1, 0, QUEEN_HEIGHT - 1)
MACHINE_DRIVER_END

/*-------------------------------------------------
/  the games
/-------------------------------------------------*/
#define PB_INPUT_PORTS(name) \
  INPUT_PORTS_START(name) \
    CORE_PORTS \
    PB_COMPORTS \
  INPUT_PORTS_END

/* lamps: 3 an LED, in whole columns past the 8 standard ones */
#define PB_LAMPCOLS(leds) ((3 * (leds) + 7) / 8 > CORE_CUSTLAMPCOL ? (3 * (leds) + 7) / 8 - CORE_CUSTLAMPCOL : 0)
#define PB_INIT(name, leds, flippers, ...) \
  PB_INPUT_PORTS(name) \
  static pb_tGameData name##GameData = { \
    { GEN_PB, pb_lcd, { flippers, 0, PB_LAMPCOLS(leds), PB_GPIOS, 0, 0, 0, 0, pb_getSol, NULL, pb_getMech } }, \
    __VA_ARGS__, leds }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }

/*-------------------------------------------------------------------
/ Alien (Pinball Brothers, 4.0): the game's own numbers, read from its pinprog (the roster) and its traffic.
/ Flipper buttons: lower left 77 (coil 14), lower right 78 (coil 2), upper left 79 (coil 16), upper right 80
/ (coil 5); their EOS switches 48, 49, 50, 53. The boards fire the flippers, slings (37 -> 3, 39 -> 15) and jets (1 -> 11, 10 -> 10,
/ 11 -> 7) themselves: the game never sends them a fire. Coin 82 (COIN 1; COIN 2-4 are 83-85), start 75, launch
/ 76, tilt 88; the service buttons escape 73, down 74, up 71, enter 72. At rest the trough's balls are on 42-47
/ (TROUGH 1-6). Its RGB LEDs: indexes 0-241. Its xeno head's tongue: a stepper on GPIO 6 (enable), 7 (direction:
/ on, out) and 8 (step), 450 steps from in to out (its pinprog's motor_config); TONGUE MICRO (switch 0) closed at
/ either end (its XENOMORPH TEST: IN/OUT closed, MIDDLE open) - mech 16. Its jaw is servo 0.
/ The set: the machine's root filesystem as the maker's image (clonezilla-live-alien40.iso) has it, as game/root.
/ pinprog runs under VPMU's ELF host in /game/alien, as the cabinet's init starts it; SDL 1.2's sound goes to its
/ OSS driver (/dev/dsp, the ELF host's), into PinMAME's sound (VPMU's sound ring). Beside it its display program vidprog, under a host of its own, as
/ S11vidprog starts it ("vidprog -2": both screens): its windows "main" 1366x768 (the backbox) and "secondary"
/ 800x480 (the playfield's screen) to its right (xinitrc's xrandr), drawn by SDL2's software renderer; its
/ videos through GStreamer (the image's, its GL plugin not loaded: GST_REGISTRY_FORK=no keeps the plugin scan
/ in its process).
/-------------------------------------------------------------------*/
#if 3 * 242 > CORE_MODOUT_LAMP_MAX
#error "Alien's 242 RGB LEDs need 726 lamps: raise CORE_MAXLAMPCOL (core.h)"
#endif
static const pb_rule alien_rules[] = {
  { 77, 14, 1 }, { 78, 2, 1 }, { 79, 16, 1 }, { 80, 5, 1 },   /* the flippers: held while the button is */
  { 37, 3, 0 }, { 39, 15, 0 },                                /* the slings */
  { 1, 11, 0 }, { 10, 10, 0 }, { 11, 7, 0 },                  /* the jets */
  { -1, 0, 0 } };
static const pb_stepper alien_steppers[] = {
  { 6, 7, 8, 450, 0, 10, 10, 0 },                             /* the tongue: TONGUE MOTOR -> TONGUE MICRO */
  { 0 } };
PB_INIT(alien, 242, FLIP_SW(FLIP_L | FLIP_U) | FLIP_SOL(FLIP_L),
  "SDL_AUDIODRIVER=dsp VPMU_ELF_READ_AHEAD=/game/alien/audio /game/alien/pinprog ; VPMU_ELF_SCREENS=1366x768,800x480 GST_REGISTRY_FORK=no /game/alien/vidprog -2 -o /var/log/vidprog.log",
  "1366x768 800x480",
  { { 77, 78, 48, 49, 79, 80, 50, 53 }, { 14, 2, 16, 5 }, 82, 75, 76, 88, { 73, 74, 71, 72 } },
  alien_rules, alien_steppers)
ROM_START(alien_40)
  ROM_REGION(0x00130000, REGION_USER1, 0)
    ROM_LOAD("game/root/game/alien/pinprog", 0x00000000, 0x000c3bd8, CRC(55297e26) SHA1(c63b4dfc50b6ac05d518505c1a383ba653c2e36e))
    ROM_LOAD("game/root/game/alien/vidprog", 0x000c4000, 0x0006b018, CRC(2a680a76) SHA1(d177649e1a4aa7f3efc879dfcf12a1825072e551))
ROM_END
CORE_GAMEDEF(alien, 40, "Alien (4.0)", 2023, "Pinball Brothers", pb, 0)
/* 4.11 (the maker's 4.1.1): the update pbap411.upd over 4.0, nearly the whole game. 4.14 (4.1.4): pbap414.upd, the two
   programs and the service menu's files, over 4.11. Their pinprogs' maps of the switches, the coils and the LEDs
   (defaultSwitchMap, defaultCoilMap, defaultLedTable: these have their symbols) are 4.0's, byte for byte */
ROM_START(alien_411)
  ROM_REGION(0x00dc0000, REGION_USER1, 0)
    ROM_LOAD("game/root/game/alien/pinprog", 0x00000000, 0x0055b5b0, CRC(49e7a838) SHA1(655b707647e84742eb8356d4bca677cb21acee4a))
    ROM_LOAD("game/root/game/alien/vidprog", 0x00560000, 0x0085fb48, CRC(395bb924) SHA1(20399f40e1735773ea24c5a657d70d68382ca915))
ROM_END
CORE_CLONEDEF(alien, 411, 40, "Alien (4.11)", 2024, "Pinball Brothers", pb, 0)

ROM_START(alien_414)
  ROM_REGION(0x00dd0000, REGION_USER1, 0)
    ROM_LOAD("game/root/game/alien/pinprog", 0x00000000, 0x00562b30, CRC(a5601608) SHA1(39e5267a220812aef14ea6bc2a4148a03191dbb7))
    ROM_LOAD("game/root/game/alien/vidprog", 0x00570000, 0x0085f818, CRC(8bfdfd22) SHA1(2be9629d89c96fd6ca12e94975bc0e740b4cb24d))
ROM_END
CORE_CLONEDEF(alien, 414, 40, "Alien (4.14)", 2026, "Pinball Brothers", pb, 0)

/*-------------------------------------------------------------------
/ Alien (Heighway Pinball, 2017), the game Pinball Brothers' came from: numbers read from its pinprog (its tables of
/ names and of the boards' lights, the same in 1.4 and 1.8). Flippers: left button 72 (coil 20), right 88 (19), upper
/ left 73 (21), upper right 89 (9); EOS 65, 66, 37, 38. Slings 17, 18, jets 0 (left), 2 (bottom), 4 (right). Coin 84
/ (COIN 1; 2-4 are 85-87), start 75, buy-in 76, launch 91, tilt 82, the coin door 83 (closed when shut); the
/ service buttons escape 80, down 79, up 78, enter 77. Optos: the drop targets 31-33, the trough 54-60 (TROUGH 1 59,
/ 2 57, 3 58, 4 54, 5 56, 6 55; its jam 60).
/ 1.4 is the maker's machine image (hpa14.img), 1.8 an update over it (hpa18.upd): the same two programs with code
/ added to them. They start as the machine's init starts them; the screens are 1280x800 and 800x480.
/-------------------------------------------------------------------*/
static const int hw_optos[] = { 31, 32, 33, 54, 55, 56, 57, 58, 59, 60, -1 };
PB_INPUT_PORTS(alienh)
static pb_tGameData alienhGameData = {
  { GEN_PB, hw_lcd, { FLIP_SW(FLIP_L | FLIP_U) | FLIP_SOL(FLIP_L), 0, PB_LAMPCOLS(200), PB_GPIOS, 0, 0, 0, 0, pb_getSol, NULL, pb_getMech } },
  "SDL_AUDIODRIVER=dsp VPMU_ELF_READ_AHEAD=/game/alien/audio /game/alien/pinprog -o /var/log/pinprog.log ; VPMU_ELF_SCREENS=1280x800,800x480 GST_REGISTRY_FORK=no /game/alien/vidprog -2 -o /var/log/vidprog.log",
  "1280x800 800x480",
  { { 72, 88, 65, 66, 73, 89, 37, 38 }, { 20, 19, 21, 9 }, 84, 75, 91, 82, { 80, 79, 78, 77 } },
  NULL, NULL, 200, PB_BOARDS_HEIGHWAY, hw_optos, 83 };
static void init_alienh(void) { core_gameData = &alienhGameData.core; }
ROM_START(alienh_14)
  ROM_REGION(0x00540000, REGION_USER1, 0)
    ROM_LOAD("game/root/game/alien/pinprog", 0x00000000, 0x00100be8, CRC(dacf3be2) SHA1(e2845196e278714f2bbc172c48717c38b2a37e83))
    ROM_LOAD("game/root/game/alien/vidprog", 0x00101000, 0x004353e8, CRC(d059dbfd) SHA1(dfd6de44caebdc130f893d7fefa140420ec24fae))
ROM_END
CORE_GAMEDEF(alienh, 14, "Alien (Heighway 1.4)", 2017, "Heighway Pinball", pb_heighway, 0)
ROM_START(alienh_18)
  ROM_REGION(0x00740000, REGION_USER1, 0)
    ROM_LOAD("game/root/game/alien/pinprog", 0x00000000, 0x00201400, CRC(126151af) SHA1(ad80253ad6eedc34be7258b41711e23a6c2f6565))
    ROM_LOAD("game/root/game/alien/vidprog", 0x00202000, 0x00536000, CRC(19b28969) SHA1(f262c0b726b5fcaa3c94b00848af698e2ea41c22))
ROM_END
CORE_CLONEDEF(alienh, 18, 14, "Alien (Heighway 1.8)", 2026, "Heighway Pinball", pb_heighway, 0)

/*-------------------------------------------------------------------
/ Queen (Pinball Brothers, 2021): the numbers are its pinprog's own (names_of_switches, names_of_drives, defaultSwitchMap,
/ defaultLedTable, by the symbols 2.04 and 2.10 have; the same tables in 2.0), on Alien's boards with newer firmware: the
/ game refuses any below 1.00 and has them blink its LEDs, alone and in groups (pb_board.h), so they report 5.00. Flipper buttons: left 77 (coil 14), right 78
/ (coil 2), and the upper right flipper's (coil 5) 80, which the right button fires too until the game maps the two
/ apart; 79 is the left button's second contact. EOS 54, 55, the upper flipper has none. Slings 52 -> 15 (left), 51 -> 3,
/ pop bumpers 15 -> 22 (left), 14 -> 7 (right), 25 -> 23 (bottom): the game maps them itself (0x57) as a ball starts.
/ No launch button: the flipper buttons choose a song, and both together start it and send the ball (coil 0). Trough 57, 58, 60-63 (TROUGH 1-6), its jam 56, the shooter
/ lane 59. Coin 82 (COIN 1; 2-4 are 83-85), start 75, tilt 88, the lock down bar 89; the service buttons escape 73, down
/ 74, up 71, enter 72. Its RGB LEDs: indexes 0-351, 309 of them there. One screen, the backbox's 1920x1080.
/ The set: the machine's root filesystem as the maker's image (clonezilla-live-queen20d.iso) has it, as game/root.
/-------------------------------------------------------------------*/
#if 3 * 352 > CORE_MODOUT_LAMP_MAX
#error "Queen's RGB LEDs need 1056 lamps: raise CORE_MAXLAMPCOL (core.h)"
#endif
static const pb_rule queen_rules[] = {
  { 77, 14, 1 }, { 78, 2, 1 }, { 78, 5, 1 },
  { 52, 15, 0 }, { 51, 3, 0 },
  { 15, 22, 0 }, { 14, 7, 0 }, { 25, 23, 0 },
  { -1, 0, 0 } };
PB_INPUT_PORTS(queen)
static pb_tGameData queenGameData = {
  { GEN_PB, queen_lcd, { FLIP_SW(FLIP_L | FLIP_U) | FLIP_SOL(FLIP_L), 0, PB_LAMPCOLS(352), PB_GPIOS, 0, 0, 0, 0, pb_getSol, NULL, pb_getMech } },
  "SDL_AUDIODRIVER=dsp VPMU_ELF_READ_AHEAD=/game/queen/audio /game/queen/pinprog -o /var/log/pinprog.log ; VPMU_ELF_SCREENS=1920x1080 GST_REGISTRY_FORK=no /game/queen/vidprog -2 -o /var/log/vidprog.log",
  "1920x1080",
  { { 77, 78, 54, 55, 79, 80, -1, -1 }, { 14, 2, -1, 5 }, 82, 75, -1, 88, { 73, 74, 71, 72 } },
  queen_rules, NULL, 352, PB_BOARDS_PB, NULL, 0, 0x0500 };
static void init_queen(void) { core_gameData = &queenGameData.core; }
ROM_START(queen_20)
  ROM_REGION(0x00530000, REGION_USER1, 0)
    ROM_LOAD("game/root/game/queen/pinprog", 0x00000000, 0x004b1bd8, CRC(e416ab63) SHA1(fdac17745b3cff1dfa07d3a390a6267e97f15a33))
    ROM_LOAD("game/root/game/queen/vidprog", 0x004b2000, 0x00072f50, CRC(0b04c98f) SHA1(529649d23bd102bda5da05b2938529356ac43a0f))
ROM_END
CORE_GAMEDEF(queen, 20, "Queen (2.0)", 2023, "Pinball Brothers", pb_queen, 0)
// 2.04 (pbq0204A.upd) goes over the image; 2.10 (pbq0210G.upd) over 2.04, whose sounds it plays too
ROM_START(queen_204)
  ROM_REGION(0x010d0000, REGION_USER1, 0)
    ROM_LOAD("game/root/game/queen/pinprog", 0x00000000, 0x00889540, CRC(fec67aa1) SHA1(1b2e4d144cde1c70e95d517b3cb7a09c5fc15a31))
    ROM_LOAD("game/root/game/queen/vidprog", 0x00890000, 0x00836088, CRC(0df9cde4) SHA1(8aa57a4453ca42f40f7559a7602e8d7c7e1e7bac))
ROM_END
CORE_CLONEDEF(queen, 204, 20, "Queen (2.04)", 2023, "Pinball Brothers", pb_queen, 0)
ROM_START(queen_210)
  ROM_REGION(0x01100000, REGION_USER1, 0)
    ROM_LOAD("game/root/game/queen/pinprog", 0x00000000, 0x008a75d0, CRC(41642da0) SHA1(d0cc9f237974df7369922b85be34f6bce854270a))
    ROM_LOAD("game/root/game/queen/vidprog", 0x008a8000, 0x0084bb08, CRC(213724f4) SHA1(78320a7705000afbb0a13623800dc5c77cd869e0))
ROM_END
CORE_CLONEDEF(queen, 210, 20, "Queen (2.10)", 2024, "Pinball Brothers", pb_queen, 0)

#endif /* HAS_PB */
