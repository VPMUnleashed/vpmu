// license:BSD-3-Clause

/************************************************************************************************
  Spooky Pinball - the PC games: on the Warden board (2023 on: Scooby-Doo, Evil Dead, ...) and on the
  PinHeck board (Halloween, Ultraman)

  The game is a Unity program for Linux on a PC in the cabinet; it drives the playfield through one
  serial board, the Warden or the PinHeck, and draws its own screen and plays its own sound. src/spooky runs it as
  Spooky ships it: the Unity player for Windows of the same Unity version, under our host
  (spooky_host.exe, beside this library), started as this machine's child process. The host gives
  the game the cabinet's Linux where it asks (its /game folder, its OS name, its board's serial
  device) and carries the board's bytes to the board's model in src/spooky, which this driver
  connects to PinMAME. The game draws its LCD in a window of its own, which the host parks out of
  sight and takes each frame from: PinMAME's screen shows them (spooky_video). The game keeps its own
  settings, audits and high scores in its /game folder, as on the cabinet.

  A set is <set>.zip on PinMAME's ROM path: Spooky's update as the cabinet has it below /game/code
  (game/code/...). On Windows the game runs from the zip as it is, nothing unpacked, on Unity's player
  for Windows, which VPMU's ROM builder puts once beside this library (unity/<Unity version>/); on Linux
  the zip is unpacked into <set>/ beside it, and the game's own Linux player runs. A folder <set>/ of the
  user's own is used as it is. The ROMs are a few of Spooky's own files in game/code, which name the
  version. What the game writes (its /game but code/) goes in PinMAME's nvram/<set>/, the host's and
  Unity's logs and temporary files in vpmu/ there.

  PinMAME numbers are the game's own (its switch, coil and servo numbers):
    switches 0-95     the board's switch inputs. The Warden's are logical: active is what the game
                      calls active (a ball on the trough's optos, a button pressed); the board
                      inverts the raw lines as the game tells it, so a table sets them already the
                      right way round, also while the game turns one round in play (Scooby-Doo's
                      Snow Ghost). The PinHeck's are its raw inputs, as wired: the game inverts
                      those it wires the other way round itself (each title's comment lists those
                      closed at rest). The flipper buttons and EOS switches (each title's own, spooky_tGameData)
                      sit in PinMAME's flipper column, so the flipper keys reach them
    solenoids 1-32    Warden outputs 0-31: the coils and the PWM outputs (flashers, motors), as
                      output + 1. The PinHeck's coils 0-23 likewise
    solenoids 51-66   Warden outputs 48-63; the PinHeck's lamp and flasher bank, its outputs 0-15
    solenoid 33       GAME ON, as SAM's and Spike's: on while the game has flipper rules on the board
    solenoid 67       SLINGS ON: on while the board has coils to fire from a switch by itself (the slingshots;
                      the game takes them off with the ball over, at a tilt and when the game ends)
    solenoids 68-71   Beetlejuice's snake topper: its head, right eye, left eye and tail
    lamps 1-n         the RGB LEDs' channels: LED k (counted from 0 across both chains) is lamps
                      3k+1, 3k+2, 3k+3 (red, green, blue); then the start and launch buttons' lights; then the
                      light kit's RGB LEDs in the same way (topper, speaker panel, buttons: each title's comment)
    mech 0-15         the servos, from the title's first servo output on (Evil Dead: 32, Scooby-Doo:
                      29; the PinHeck's from servo 0): the angle (0-180), for a continuous servo its
                      value (a 0xBF command); -1 before the game set one
    mech 16           the stepper's position, mm from home
    mech 17           the number sign (Beetlejuice's NOW SERVING, Looney Tunes' turn-o-matic): 0-99, -1 while
                      it is off
    mech 18           a topper's motor that VPMU turns (spooky_sync_topper; Evil Dead's): where it stands, 0-359
                      degrees, 0 with the topper down; -1 for none
    mech 19           Looney Tunes' light kit: the show the game asks it for, 0 for none
  Coils, flashers and LEDs are levels: modulated outputs hold them as 0-1, the solenoid and lamp
  bits say whether they are on at all.
************************************************************************************************/

#include "driver.h"
#include "core.h"
#include "cpuintrf.h"
#include "usrintrf.h"
#include "spooky.h"
#include "../spooky/spooky_public.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if HAS_SPOOKY

#define SPOOKY_CPU_HZ     1000000
#define SPOOKY_IO_HZ      1000   /* the board's I/O every millisecond */
#define SPOOKY_SWITCHES   96
#define SPOOKY_OUTPUTS    64
#define SPOOKY_GAMEONSOL  33
#define SPOOKY_GAMEONBIT  0x10   /* its bit in solenoids2, where the core takes SAM's */
#define SPOOKY_FIRSTCUSTSOL CORE_FIRSTCUSTSOL /* 51: outputs 48-63 */
#define SPOOKY_NCUSTSOLS  21
#define SPOOKY_SLINGSOL   67     /* no output: SLINGS ON */
#define SPOOKY_SNAKESOL   68     /* Beetlejuice's snake topper, four of them */
#define SPOOKY_SERVOS     16
#define SPOOKY_STEPPERMECH 16
#define SPOOKY_SIGNMECH   17
#define SPOOKY_TOPPERMECH 18
#define SPOOKY_SHOWMECH   19
#define SPOOKY_COILSHOW_MS 40.0 /* the least time a pulse shows to a table (spooky_sync_coils) */
#define SPOOKY_MECHS      20
#define SPOOKY_WIDTH      1280   /* PinMAME's screen: the game's LCD (spooky_video), scaled to this size */
#define SPOOKY_HEIGHT     720
#define SPOOKY_WIDTH2     540    /* a second screen, upright (Scooby-Doo's topper), below the first */
#define SPOOKY_HEIGHT2    960

/* A title's switch numbers PinMAME's keys reach, its LEDs and its window */
typedef struct {
  int flip[8];   /* left button, right button, left EOS, right EOS, then the same for the upper flippers (-1: none) */
  int coin, start, launch, action, tilt;
  int menu[4];   /* back, minus (volume down), plus (volume up), select (menu) */
} spooky_tSwitches;

/* A topper: a motor and the switch it closes once a turn, which the game stops it by (spooky_sync_topper); or
   Beetlejuice's snake, on lines of the board's own */
typedef struct {
  int motor;     /* the board's output */
  int sw;        /* the switch, active while the topper is down */
  int turnMs;    /* a turn at full level; 0: no such topper */
  int snake;     /* the snake */
} spooky_tTopper;

/* What a player says to the snake: the port the game looks for the cabinet's speech program at, its file of the phrases
   it knows, which it writes at each start, and the sentences it knows without it; the name with the * counts in the
   middle of a sentence as well (spooky_public.h's speech) */
#define SPOOKY_SNAKE_HEARS "12346=code/config/beetlejuice_trained_phrases.json=" \
  "*BEETLEJUICE;WHAT IS YOUR NAME;WHAT'S YOUR NAME;TAKE THE GLASS OFF;TAKE OFF THE GLASS;BY ALL MEANS;BARLOW;GADGET"

/* A machine's light kit, a board of its own on a serial line of its own, which runs its own firmware out of the set
   (Looney Tunes' set has none: "the device=", and the LEDs of its topper, speakers and buttons for chains) */
typedef struct {
  int leds;
  const char *line;      /* "the device the game opens it by=its firmware" (spooky_public.h) */
  const char *chains;    /* its LEDs' pins, in the order the lamps have them */
} spooky_tKit;

typedef struct {
  core_tGameData core;
  const char *player;    /* the Unity player's folder below /game */
  const char *unity;     /* the Unity version the game was made with: its player for Windows is kept once beside VPMU */
  const char *folders;   /* the cabinet's folders below /game that the game writes in, space-separated */
  spooky_tSwitches sw;
  int leds;              /* the RGB LEDs on the board's chains */
  int width, height;     /* the game's window */
  int firstServo;        /* the output of its first servo, mech 0 */
  int startLight;        /* the start button's light in the board's two cabinet-light bits, 0 or 1; the launch button's is the other */
  const char *shell;     /* what the cabinet's shell answers the game, "text in the command=answer;..." (NULL: nothing) */
  const char *second;    /* its second program, for a display of its own: folder below /game and name (NULL: none), */
  const char *secondLine; /* and the serial line between the two, "the game's device=the program's" */
  const char *loaded;    /* a text of the line the game logs once it has loaded, for a game that loads a file a frame:
                            until then its frames run faster than the rate it asks for (NULL: its own rate throughout) */
  const char *board;     /* NULL the Warden, "pinheck" the PinHeck */
  int boardTitle;        /* the PinHeck's: the game its flash names (0 Halloween, 1 Ultraman) */
  const char *seed;      /* files the game needs in its state folder before its first boot, "target=source ..." */
  const char *rest;      /* switches the machine starts closed, space-separated: those closed at rest (a table may change them) */
  const char *godot;     /* a game on Godot: the engine's version (NULL: a Unity game); its set's zip is its pack */
  const char *port;      /* the name it opens its board by, where it is not /dev/WARDEN (NULL: the board's own) */
  const char *first;     /* a settings file its state folder starts with, "target=text" (NULL: none) */
  spooky_tTopper topper;
  const spooky_tKit *kit;   /* NULL: none */
} spooky_tGameData;

static const spooky_tGameData *spooky_game(void) { return (const spooky_tGameData *)core_gameData; }

static struct {
  int running, warned;
  UINT8 swState[SPOOKY_SWITCHES];
  UINT32 swSeen[SPOOKY_SWITCHES];
  UINT8 swAgain[SPOOKY_SWITCHES];
  int mech[SPOOKY_MECHS];
  UINT32 coilPulses[SPOOKY_OUTPUTS];
  UINT8 coilWasOn[SPOOKY_OUTPUTS];
  UINT8 coilLevel[SPOOKY_OUTPUTS];     /* the level PinMAME shows: the board's, a pulse held on */
  double coilShowUntil[SPOOKY_OUTPUTS];
  unsigned frames;
  int slingsOn;                        /* solenoid 67 */
  UINT8 snake[4];                      /* solenoids 68-71 */
  double topperTurn, topperAt;         /* the topper: where in its turn (0-1, 0 down), and when that was */
  double topperStop;                   /* until when its motor runs on once the game stops it */
  int topperLevel;                     /* the level it runs on at */
  int topperDown, topperTheirs;        /* its switch as VPMU set it last; a table sets it itself */
  UINT32 topperSeen;                   /* the switch's changes after VPMU's own last one */
  int lcdShown, lcdShown2;             /* the screens have had a frame of the game's */
  int lcdCalled, lcdCalled2;           /* their renderers have run (core_video_unchanged) */
} locals;

#ifdef LIBPINMAME
extern int libpinmame_microphone;   /* the host lets a game listen to its player (PinmameSetMicrophone) */
extern void libpinmame_log_info(const char *format, ...);
static void spooky_log(const char *line) { libpinmame_log_info("Spooky: %s", line); }
#else
static void spooky_log(const char *line) { logerror("Spooky: %s\n", line); }
#endif

static double spooky_now(void) { return timer_get_time() * 1000.0; }

/*-------------------------------------------------
/  the CPU: the clock for the board's I/O
/-------------------------------------------------*/
int spookycpu_ICount;

void spookycpu_init(void) {}
void spookycpu_reset(void *param) { (void)param; }
void spookycpu_exit(void) {}

int spookycpu_execute(int cycles)
{
  spookycpu_ICount = 0;
  return cycles;
}

/* cpuintrf_init_cpu() refuses a CPU without a context, though this one has none */
unsigned spookycpu_get_context(void *dst) { (void)dst; return sizeof(void *); }
void spookycpu_set_context(void *src) { (void)src; }
unsigned spookycpu_get_reg(int regnum) { (void)regnum; return 0; }
void spookycpu_set_reg(int regnum, unsigned val) { (void)regnum; (void)val; }
void spookycpu_set_irq_line(int irqline, int state) { (void)irqline; (void)state; }
void spookycpu_set_irq_callback(int (*callback)(int irqline)) { (void)callback; }

const char *spookycpu_info(void *context, int regnum)
{
  (void)context;
  switch (regnum) {
  case CPU_INFO_NAME: return "Spooky";
  case CPU_INFO_FAMILY: return "PC (the game's own process)";
  case CPU_INFO_VERSION: return "1.0";
  case CPU_INFO_FILE: return __FILE__;
  case CPU_INFO_CREDITS: return "the Warden and PinHeck boards' models";
  }
  return "";
}

unsigned spookycpu_dasm(char *buffer, unsigned pc) { (void)pc; strcpy(buffer, "???"); return 4; }

static MEMORY_READ32_START(spooky_readmem)
  { 0x00000000, 0x00000003, MRA32_NOP },
MEMORY_END

static MEMORY_WRITE32_START(spooky_writemem)
  { 0x00000000, 0x00000003, MWA32_NOP },
MEMORY_END

/*-------------------------------------------------
/  switch numbers <-> PinMAME's matrix (12 columns of 8)
/    0-95 matrix entries 0-95, except that the title's flipper switches and the numbers 88-95
/         trade places: the flipper switches go to column 11, PinMAME's flipper column
/-------------------------------------------------*/
static int spooky_flipSlot(int k)
{
  static const int slot[8] = { 3, 1, 2, 0, 7, 5, 6, 4 }; /* entry 88 + k holds flip[slot[k]] */
  return spooky_game()->sw.flip[slot[k]];
}

static int spooky_swap(int n)
{
  int k;
  for (k = 0; k < 8; k++) {
    const int flip = spooky_flipSlot(k);
    if (flip < 0) continue;
    if (n == flip) return 88 + k;
    if (n == 88 + k) return flip;
  }
  return n;
}

static int spooky_sw2m(int no) { return no >= 0 && no < SPOOKY_SWITCHES ? spooky_swap(no) : 127; }
static int spooky_m2sw(int col, int row) { const int m = col * 8 + row; return m < SPOOKY_SWITCHES ? spooky_swap(m) : -1; }

/* lamp n <-> matrix entry n - 1; the core passes and expects matrix columns counted from 1 */
static int spooky_lamp2m(int no) { return no + 7; }
static int spooky_m2lamp(int col, int row) { return (col - 1) * 8 + row + 1; }

/*-------------------------------------------------
/  the cabinet keys
/-------------------------------------------------*/
#define SPOOKY_COMPORTS \
  PORT_START /* 2: CORE_COREINPORT */ \
    COREPORT_BITDEF(  0x0001, IPT_COIN1,        IP_KEY_DEFAULT) \
    COREPORT_BITDEF(  0x0002, IPT_START1,       IP_KEY_DEFAULT) \
    COREPORT_BIT(     0x0004, "Launch",         KEYCODE_ENTER) \
    COREPORT_BIT(     0x0008, "Action",         KEYCODE_SPACE) \
    COREPORT_BIT(     0x0010, "Tilt",           KEYCODE_INSERT) \
    COREPORT_BIT(     0x0020, "Back",           KEYCODE_7) \
    COREPORT_BIT(     0x0040, "Volume Down",    KEYCODE_8) \
    COREPORT_BIT(     0x0080, "Volume Up",      KEYCODE_9) \
    COREPORT_BIT(     0x0100, "Menu",           KEYCODE_0)

static SWITCH_UPDATE(spooky)
{
  const spooky_tSwitches *sw = &spooky_game()->sw;
  int i;
  if (!inports) return;
  if (sw->coin >= 0) core_setSw(sw->coin, inports[CORE_COREINPORT] & 0x0001);
  if (sw->start >= 0) core_setSw(sw->start, inports[CORE_COREINPORT] & 0x0002);
  if (sw->launch >= 0) core_setSw(sw->launch, inports[CORE_COREINPORT] & 0x0004);
  if (sw->action >= 0) core_setSw(sw->action, inports[CORE_COREINPORT] & 0x0008);
  if (sw->tilt >= 0) core_setSw(sw->tilt, inports[CORE_COREINPORT] & 0x0010);
  for (i = 0; i < 4; i++) if (sw->menu[i] >= 0) core_setSw(sw->menu[i], inports[CORE_COREINPORT] & (0x0020 << i));
}

/*-------------------------------------------------
/  the I/O
/-------------------------------------------------*/
/* A table sets switches from its own thread, and VPX runs a frame's physics in a burst: a fast ball
   through a trigger closes and opens it within a fraction of a millisecond, between two looks here.
   The core counts each change, so such a closure still reaches the board - active, then inactive */
static volatile UINT32 spooky_swChanges[128];

static void spooky_swChanged(int m)
{
  if (m >= 0 && m < 128) spooky_swChanges[m]++;
}

static void spooky_sync_switches(double now)
{
  int i;
  for (i = 0; i < SPOOKY_SWITCHES; i++) {
    /* the count, then the level. core_setSw clears the bit, sets the level and only then counts, so
       a level that disagrees with the count's parity is a change half made: it waits for the next look */
    const UINT32 changes = spooky_swChanges[spooky_sw2m(i) & 127];
    const UINT8 active = core_getSw(i) ? 1 : 0;
    const int moved = active != locals.swState[i];
    if (moved != (int)((changes - locals.swSeen[i]) & 1) && !locals.swAgain[i]) {
      locals.swAgain[i] = 1;
      continue;
    }
    locals.swAgain[i] = 0;
    if (moved) {
      locals.swState[i] = active;
      spooky_pinmame_set_switch(i, active, now);
    } else if (changes != locals.swSeen[i]) { /* changed and changed back since the last look */
      spooky_pinmame_set_switch(i, !active, now);
      spooky_pinmame_set_switch(i, active, now);
    }
    locals.swSeen[i] = changes;
  }
}

/* A topper that a motor opens and closes, once a turn, with a switch closed while it is down (Evil Dead's book: the
   game runs the motor and stops it at the switch, or half a turn on to leave it open; with no switch it logs an
   error and runs it blind). A table need not play the switch's part: the motor turns here, at the level the game gives
   it, and closes it. A table that sets the switch itself has it from then on */
#define SPOOKY_TOPPER_DOWN 0.06   /* the switch is closed this part of a turn either side of down */
#define SPOOKY_TOPPER_COAST 40.0  /* the motor runs on this long (ms): two halves of a turn, as the game times them, reach the switch */
static void spooky_sync_topper(double now)
{
  const spooky_tTopper *t = &spooky_game()->topper;
  int down, level;
  if (!t->turnMs || locals.topperTheirs) return;
  if (spooky_swChanges[spooky_sw2m(t->sw) & 127] != locals.topperSeen) {
    locals.topperTheirs = 1;
    locals.mech[SPOOKY_TOPPERMECH] = -1;
    spooky_log("the table sets the topper's switch: VPMU's own motor is off");
    return;
  }
  level = spooky_pinmame_output(t->motor);
  if (level) {
    locals.topperLevel = level;
    locals.topperStop = now + SPOOKY_TOPPER_COAST;
  }
  else if (now < locals.topperStop) level = locals.topperLevel;
  locals.topperTurn += (now - locals.topperAt) / t->turnMs * level / 255.0;
  locals.topperTurn -= (int)locals.topperTurn;
  locals.topperAt = now;
  locals.mech[SPOOKY_TOPPERMECH] = (int)(locals.topperTurn * 360.0);
  down = locals.topperTurn < SPOOKY_TOPPER_DOWN || locals.topperTurn >= 1.0 - SPOOKY_TOPPER_DOWN;
  if (down != locals.topperDown) {
    locals.topperDown = down;
    core_setSw(t->sw, down);
    locals.topperSeen = spooky_swChanges[spooky_sw2m(t->sw) & 127];
  }
}

/* the flipper rule on a button, for the core's flipper outputs: its coils' level */
static int spooky_flipper_on(int button)
{
  int k, b, high, low, eos;
  if (button < 0) return 0;
  for (k = 0; k < 8; k++)
    if (spooky_pinmame_flipper_rule(k, &b, &high, &low, &eos) && b == button)
      return (high >= 0 && spooky_pinmame_output(high)) || (low >= 0 && spooky_pinmame_output(low));
  return 0;
}

/* PinMAME runs a video frame of emulated time (16.7 ms) in one burst, then waits for real time to
   catch up. The game's commands arrive during the wait and are taken at the start of the next burst,
   so a pulse shorter than a frame (Evil Dead's auto launchers: 14 ms) goes on and off within one
   burst, and a table, which reads the coils in real time, almost never sees it. So a pulse shows for
   SPOOKY_COILSHOW_MS of emulated time at least: still on at the end of two frames, it is there for
   about two frames of real time. A pulse the game repeats within that time shows as one. The board,
   and so the game, keeps the real timing */
static void spooky_sync_coils(double now)
{
  int i;
  UINT32 sols = 0, sols2;
  const spooky_tSwitches *sw = &spooky_game()->sw;
  for (i = 0; i < SPOOKY_OUTPUTS; i++) {
    const int sol = i < 32 ? i + 1 : i >= 48 ? SPOOKY_FIRSTCUSTSOL + i - 48 : 0;
    const unsigned level = spooky_pinmame_output(i);
    if (level && !locals.coilWasOn[i]) {
      locals.coilPulses[i]++;
      locals.coilShowUntil[i] = now + SPOOKY_COILSHOW_MS;
    }
    locals.coilWasOn[i] = level != 0;
    if (level) locals.coilLevel[i] = (UINT8)level;
    else if (now >= locals.coilShowUntil[i]) locals.coilLevel[i] = 0;
    if (!sol) continue;
    coreGlobals.physicOutputState[CORE_MODOUT_SOL0 + sol - 1].value = locals.coilLevel[i] / 255.0f;
    if (locals.coilLevel[i] && sol <= 32) sols |= CORE_SOLBIT(sol);
  }
  coreGlobals.solenoids = coreGlobals.pulsedSolState = sols;
  /* written once, below: a table reads it from its own thread at any time, and bits cleared here to be set again a
     moment later would show it GAME ON and a held flipper going off and on */
  sols2 = coreGlobals.solenoids2 & ~(UINT32)(CORE_LLFLIPSOLBITS | CORE_LRFLIPSOLBITS | SPOOKY_GAMEONBIT);
  if (spooky_flipper_on(sw->flip[0])) sols2 |= CORE_LLFLIPSOLBITS;
  if (spooky_flipper_on(sw->flip[1])) sols2 |= CORE_LRFLIPSOLBITS;
  /* GAME ON: the game puts its flipper rules on the board while a ball is in play and takes them
     off when it drains, at a tilt and when the game ends */
  {
    const int gameOn = spooky_pinmame_flippers_enabled();
    if (gameOn) sols2 |= SPOOKY_GAMEONBIT;
    coreGlobals.solenoids2 = sols2;
    coreGlobals.physicOutputState[CORE_MODOUT_SOL0 + SPOOKY_GAMEONSOL - 1].value = gameOn ? 1.0f : 0.0f;
  }
  locals.slingsOn = spooky_pinmame_autocoils_on();
  coreGlobals.physicOutputState[CORE_MODOUT_SOL0 + SPOOKY_SLINGSOL - 1].value = locals.slingsOn ? 1.0f : 0.0f;
  for (i = 0; i < 4; i++) {
    locals.snake[i] = (UINT8)spooky_pinmame_topper_line(i);
    coreGlobals.physicOutputState[CORE_MODOUT_SOL0 + SPOOKY_SNAKESOL + i - 1].value = locals.snake[i] ? 1.0f : 0.0f;
  }
}

static INTERRUPT_GEN(spooky_io)
{
  if (locals.running) {
    const double now = spooky_now();
    spooky_sync_topper(now);
    spooky_sync_switches(now);
    spooky_pinmame_pump(now);
    spooky_sync_coils(now);
  }
}

static void spooky_sync_lamps(void)
{
  const int leds = spooky_game()->leds, cab = spooky_pinmame_cabinet_lights();
  const double now = spooky_now();
  UINT8 matrix[CORE_MAXLAMPCOL];
  int i, c;
  memset(matrix, 0, sizeof(matrix));
  for (i = 0; i < leds; i++) {
    unsigned char rgb[3];
    spooky_pinmame_led(i, rgb, now);
    for (c = 0; c < 3; c++) {
      const int lamp = 3 * i + c;
      coreGlobals.physicOutputState[CORE_MODOUT_LAMP0 + lamp].value = rgb[c] / 255.0f;
      if (rgb[c]) matrix[lamp / 8] |= 1 << (lamp % 8);
    }
  }
  /* the buttons' lights after the LEDs: start, launch. The board's bits are on when clear */
  for (c = 0; c < 2; c++) {
    const int lamp = 3 * leds + c, on = !(cab & (1 << (c ^ spooky_game()->startLight)));
    coreGlobals.physicOutputState[CORE_MODOUT_LAMP0 + lamp].value = on ? 1.0f : 0.0f;
    if (on) matrix[lamp / 8] |= 1 << (lamp % 8);
  }
  /* then the light kit's LEDs */
  locals.mech[SPOOKY_SHOWMECH] = spooky_pinmame_kit_show();
  if (spooky_game()->kit)
    for (i = 0; i < spooky_game()->kit->leds; i++) {
      unsigned char rgb[3];
      spooky_pinmame_kit_led(i, rgb);
      for (c = 0; c < 3; c++) {
        const int lamp = 3 * (leds + i) + 2 + c;
        coreGlobals.physicOutputState[CORE_MODOUT_LAMP0 + lamp].value = rgb[c] / 255.0f;
        if (rgb[c]) matrix[lamp / 8] |= 1 << (lamp % 8);
      }
    }
  /* each column written once: a table reads them from its own thread, and must not see lit lamps go off in between */
  for (i = 0; i < CORE_MAXLAMPCOL; i++) coreGlobals.lampMatrix[i] = matrix[i];
}

static INTERRUPT_GEN(spooky_vblank)
{
  char reason[128];
  int i;
  if (locals.running) {
    spooky_sync_lamps();
    for (i = 0; i < SPOOKY_SERVOS; i++) {
      const int out = spooky_game()->firstServo + i, v = spooky_pinmame_servo360(out);
      locals.mech[i] = v >= 0 ? v : spooky_pinmame_servo(out);
    }
    locals.mech[SPOOKY_STEPPERMECH] = spooky_pinmame_stepper_mm();
    locals.mech[SPOOKY_SIGNMECH] = spooky_pinmame_number_sign();
    /* the log: how the first minute goes, then once a minute */
    locals.frames++;
    if (locals.frames == 60 || locals.frames == 300 || locals.frames == 900 || locals.frames == 1800 || locals.frames % 3600 == 0) {
      char line[1024], counters[600], tally[700];
      int k, at = 0;
      spooky_pinmame_counters(counters, sizeof(counters));
      snprintf(line, sizeof(line), "%u frames run: %s", locals.frames, counters);
      spooky_log(line);
      tally[0] = 0;
      for (k = 0; k < SPOOKY_OUTPUTS && at < (int)sizeof(tally) - 16; k++)
        if (locals.coilPulses[k]) {
          at += snprintf(tally + at, sizeof(tally) - at, "%s%dx%u", at ? " " : "", k, (unsigned)locals.coilPulses[k]);
          locals.coilPulses[k] = 0;
        }
      snprintf(line, sizeof(line), "outputs on since the last line (Warden output x times): %s", at ? tally : "none");
      spooky_log(line);
    }
    if (locals.frames % 60 == 1 && spooky_pinmame_preparing(reason, sizeof(reason)) >= 0)
      usrintf_showmessage_secs(2, "Spooky: %s", reason);
    if (!locals.warned && !spooky_pinmame_running(reason, sizeof(reason))) {
      locals.warned = 1;
      usrintf_showmessage_secs(30, "Spooky: %s", reason);
      spooky_log(reason);
    }
  }
  core_updateSw(0); /* the flippers are the board's own (FLIP_SOL) */
}

/* what the vblank took of it this frame: the host (a VPX table's GetMech) asks from its own thread */
static int spooky_getMech(int mechNo)
{
  return mechNo >= 0 && mechNo < SPOOKY_MECHS ? locals.mech[mechNo] : 0;
}

/* the solenoids PinMAME numbers 51 on: outputs 48-63, then SLINGS ON and the snake topper's */
static int spooky_getSol(int solNo)
{
  if (solNo < SPOOKY_FIRSTCUSTSOL || solNo >= SPOOKY_FIRSTCUSTSOL + SPOOKY_NCUSTSOLS) return 0;
  if (solNo == SPOOKY_SLINGSOL) return locals.slingsOn;
  if (solNo >= SPOOKY_SNAKESOL) return locals.snake[solNo - SPOOKY_SNAKESOL];
  return locals.coilLevel[48 + solNo - SPOOKY_FIRSTCUSTSOL]; /* as spooky_sync_coils shows it */
}

/*-------------------------------------------------
/  PinMAME's screen: the game's LCD. The game draws in a window of its own; its host takes each frame
/  there and the subsystem hands the newest over (spooky_pinmame_screen), scaled to this screen. Black
/  until the first; a frame not new leaves the screen as it is
/-------------------------------------------------*/
static PINMAME_VIDEO_UPDATE(spooky_video)
{
  int r = -1;
  (void)layout; (void)cliprect;
  if (bitmap->depth == 32 && bitmap->width >= SPOOKY_WIDTH && bitmap->height >= SPOOKY_HEIGHT) {
    const int pitch = (int)(((UINT8 *)bitmap->line[1] - (UINT8 *)bitmap->line[0]) / 4);
    r = spooky_pinmame_screen(0, (unsigned int *)bitmap->line[0], pitch, SPOOKY_WIDTH, SPOOKY_HEIGHT);
  }
  if (r > 0) locals.lcdShown = 1;
  else if (!locals.lcdShown) {
    struct rectangle own = { 0, SPOOKY_WIDTH - 1, 0, SPOOKY_HEIGHT - 1 };   /* not a second screen's part below */
    fillbitmap(bitmap, 0, &own);
  }
  if (locals.lcdCalled && (r == 0 || !locals.lcdShown)) core_video_unchanged(); /* the screen as before (none new, or still black): hosts skip it */
  locals.lcdCalled = 1;
}

static core_tLCDLayout spooky_lcd[] = {
  {0, 0, SPOOKY_HEIGHT, SPOOKY_WIDTH, CORE_VIDEO, (genf *)spooky_video, NULL},
  {0}
};

/* a second program's screen goes below the first on PinMAME's, as display 1 of its own for a table */
static PINMAME_VIDEO_UPDATE(spooky_video2)
{
  int r = -1;
  (void)layout; (void)cliprect;
  if (bitmap->depth == 32 && bitmap->width >= SPOOKY_WIDTH2 && bitmap->height >= SPOOKY_HEIGHT + SPOOKY_HEIGHT2) {
    const int pitch = (int)(((UINT8 *)bitmap->line[1] - (UINT8 *)bitmap->line[0]) / 4);
    r = spooky_pinmame_screen(1, (unsigned int *)bitmap->line[SPOOKY_HEIGHT], pitch, SPOOKY_WIDTH2, SPOOKY_HEIGHT2);
  }
  if (r > 0) locals.lcdShown2 = 1;
  else if (!locals.lcdShown2 && bitmap->height >= SPOOKY_HEIGHT + SPOOKY_HEIGHT2) {
    struct rectangle below = { 0, SPOOKY_WIDTH - 1, SPOOKY_HEIGHT, SPOOKY_HEIGHT + SPOOKY_HEIGHT2 - 1 };
    fillbitmap(bitmap, 0, &below);
  }
  if (locals.lcdCalled2 && (r == 0 || !locals.lcdShown2)) core_video_unchanged(); /* the screen as before (none new, or still black): hosts skip it */
  locals.lcdCalled2 = 1;
}

static core_tLCDLayout spooky_lcd2[] = {
  {0, 0, SPOOKY_HEIGHT, SPOOKY_WIDTH, CORE_VIDEO, (genf *)spooky_video, NULL},
  {SPOOKY_HEIGHT, 0, SPOOKY_HEIGHT2, SPOOKY_WIDTH2, CORE_VIDEO, (genf *)spooky_video2, NULL},
  {0}
};

/*-------------------------------------------------
/  the machine
/-------------------------------------------------*/
/* The set on PinMAME's ROM path, where PinMAME's loader finds its ROMs: the folder <set>/, and <set>.zip,
   which the subsystem unpacks into that folder beside it (spooky_public.h). The folder is named even when it
   is not there yet */
static int spooky_find_set(char *folder, int folder_size, char *zip, int zip_size)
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

static MACHINE_INIT(spooky)
{
  static char set[1024], zip[1024], state[1024];
  spooky_start_info info;
  char error[256];
  int i;

  memset(&locals, 0, sizeof(locals));
  for (i = 0; i < SPOOKY_MECHS; i++) locals.mech[i] = -1;
  spooky_pinmame_set_log(spooky_log);
  if (!spooky_find_set(set, sizeof(set), zip, sizeof(zip))) {
    usrintf_showmessage_secs(30, "Spooky: the set %s is not on the ROM path (a folder or a zip)", Machine->gamedrv->name);
    spooky_log("the set is not on the ROM path (a folder or a zip)");
    return;
  }
  spooky_log(set);
  if (zip[0]) spooky_log(zip);
  /* what the game writes: a folder of its own in PinMAME's NVRAM folder */
  if (osd_get_full_path(FILETYPE_NVRAM, 0, Machine->gamedrv->name, state, sizeof(state))) state[0] = 0;
  /* the core counts lamps in whole columns: the LEDs' channels and the two buttons' lights */
  coreGlobals.nLamps = 8 * (CORE_CUSTLAMPCOL + core_gameData->hw.lampCol);
  coreGlobals.nSolenoids = SPOOKY_FIRSTCUSTSOL - 1 + SPOOKY_NCUSTSOLS;
  coreGlobals.nGI = 0;
  /* the board only reports levels, which the I/O writes as the outputs' values: no integrator */
  core_set_pwm_output_driver_value(CORE_MODOUT_LAMP0, coreGlobals.nLamps);
  core_set_pwm_output_driver_value(CORE_MODOUT_SOL0, coreGlobals.nSolenoids);
  /* what is active at rest - the trough's balls - starts so in PinMAME's matrix too: a table sets it. The inputs
     closed at rest (a PinHeck's optos while empty) start closed here */
  if (spooky_game()->rest) {
    const char *p = spooky_game()->rest;
    while (*p) {
      const int n = atoi(p);
      if (n >= 0 && n < SPOOKY_SWITCHES) core_setSw(n, 1);
      while (*p && *p != ' ') p++;
      while (*p == ' ') p++;
    }
  }
  if (spooky_game()->topper.turnMs) {   /* the topper starts down */
    core_setSw(spooky_game()->topper.sw, 1);
    locals.topperDown = 1;
    locals.topperAt = spooky_now();
    locals.topperSeen = spooky_swChanges[spooky_sw2m(spooky_game()->topper.sw) & 127];
  }
  for (i = 0; i < SPOOKY_SWITCHES; i++) {
    locals.swState[i] = core_getSw(i) ? 1 : 0;
    locals.swSeen[i] = spooky_swChanges[spooky_sw2m(i) & 127];
  }
  core_swChangedHook = spooky_swChanged;

  memset(&info, 0, sizeof(info));
  info.set = set;
  info.zip = zip[0] ? zip : NULL;
  info.state = state[0] ? state : NULL;
  info.player = spooky_game()->player;
  info.unity = spooky_game()->unity;
  info.folders = spooky_game()->folders;
  info.shell = spooky_game()->shell;
  info.second = spooky_game()->second;
  info.second_line = spooky_game()->secondLine;
  info.loaded = spooky_game()->loaded;
  info.second_width = SPOOKY_HEIGHT2;   /* its window lies on its side */
  info.second_height = SPOOKY_WIDTH2;
  info.width = spooky_game()->width;
  info.height = spooky_game()->height;
  info.board = spooky_game()->board;
  info.board_title = spooky_game()->boardTitle;
  info.snake = spooky_game()->topper.snake;
#ifdef LIBPINMAME
  if (spooky_game()->topper.snake && libpinmame_microphone) info.speech = SPOOKY_SNAKE_HEARS;
#endif
  info.seed = spooky_game()->seed;
  info.first = spooky_game()->first;
  if (spooky_game()->kit) { info.kit = spooky_game()->kit->line; info.kit_chains = spooky_game()->kit->chains; }
  info.godot = spooky_game()->godot;
  info.port = spooky_game()->port;
  if (!spooky_pinmame_start(&info, error, sizeof(error))) {
    usrintf_showmessage_secs(30, "Spooky: %s", error);
    spooky_log(error);
    core_swChangedHook = NULL;
    return;
  }
  /* the board's switches as PinMAME has them, before the game asks */
  for (i = 0; i < SPOOKY_SWITCHES; i++) spooky_pinmame_set_switch(i, locals.swState[i], spooky_now());
  locals.running = 1;
  spooky_log("the machine runs");
}

static MACHINE_STOP(spooky)
{
  locals.running = 0;
  core_swChangedHook = NULL;
  spooky_pinmame_stop();
}

/*-------------------------------------------------
/  sound: the game plays its own; the host brings it here (spooky_pinmame_sound), so it is VPX's to place and to mix
/-------------------------------------------------*/
#define SPOOKY_AUDIO_RATE 44100
static int spooky_stream = -1;

static void spooky_snd_update(int num, INT16 **buffer, int length)
{
  (void)num;
  if (length <= 0) return;
  if (!spooky_pinmame_sound(buffer[0], buffer[1], length)) {
    memset(buffer[0], 0, (size_t)length * sizeof(INT16));
    memset(buffer[1], 0, (size_t)length * sizeof(INT16));
  }
}

static int spooky_sh_start(const struct MachineSound *msound)
{
  const char *names[] = { "Spooky Left", "Spooky Right" };
  const int vol[2] = { MIXER(100, MIXER_PAN_LEFT), MIXER(100, MIXER_PAN_RIGHT) };
  (void)msound;
  spooky_stream = stream_init_multi(2, names, vol, SPOOKY_AUDIO_RATE, 0, spooky_snd_update);
  return spooky_stream < 0;
}

static void spooky_sh_stop(void) { spooky_stream = -1; }

static struct CustomSound_interface spooky_sndInt = { spooky_sh_start, spooky_sh_stop, 0 };

MACHINE_DRIVER_START(spooky)
  MDRV_IMPORT_FROM(PinMAME)
  MDRV_CORE_INIT_RESET_STOP(spooky, NULL, spooky)
  MDRV_CPU_ADD_TAG("mcpu", SPOOKY, SPOOKY_CPU_HZ)
  MDRV_CPU_MEMORY(spooky_readmem, spooky_writemem)
  MDRV_CPU_VBLANK_INT(spooky_vblank, 1)
  MDRV_CPU_PERIODIC_INT(spooky_io, SPOOKY_IO_HZ)
  MDRV_SWITCH_UPDATE(spooky)
  MDRV_SWITCH_CONV(spooky_sw2m, spooky_m2sw)
  MDRV_LAMP_CONV(spooky_lamp2m, spooky_m2lamp)
  MDRV_SCREEN_SIZE(SPOOKY_WIDTH, SPOOKY_HEIGHT)
  MDRV_VISIBLE_AREA(0, SPOOKY_WIDTH - 1, 0, SPOOKY_HEIGHT - 1)
  MDRV_VIDEO_ATTRIBUTES(VIDEO_TYPE_RASTER | VIDEO_RGB_DIRECT | VIDEO_NEEDS_6BITS_PER_GUN)   /* 32-bit colour, as the game's */
  MDRV_SOUND_ADD(CUSTOM, spooky_sndInt)
  MDRV_SOUND_ATTRIBUTES(SOUND_SUPPORTS_STEREO)
MACHINE_DRIVER_END

/* a game with a second program: PinMAME's screen holds that one's below the LCD (spooky_lcd2) */
MACHINE_DRIVER_START(spooky2)
  MDRV_IMPORT_FROM(spooky)
  MDRV_SCREEN_SIZE(SPOOKY_WIDTH, SPOOKY_HEIGHT + SPOOKY_HEIGHT2)
  MDRV_VISIBLE_AREA(0, SPOOKY_WIDTH - 1, 0, SPOOKY_HEIGHT + SPOOKY_HEIGHT2 - 1)
MACHINE_DRIVER_END

/*-------------------------------------------------
/  the games
/-------------------------------------------------*/
#define SPOOKY_INPUT_PORTS(name) \
  INPUT_PORTS_START(name) \
    CORE_PORTS \
    SPOOKY_COMPORTS \
  INPUT_PORTS_END

/* lamps: the LEDs' three channels each, then the two buttons' lights, then the light kit's LEDs, in whole columns past the 8
   standard ones */
#define SPOOKY_LAMPCOLS(leds) ((3 * (leds) + 2 + 7) / 8 > CORE_CUSTLAMPCOL ? (3 * (leds) + 2 + 7) / 8 - CORE_CUSTLAMPCOL : 0)
#define SPOOKY_CORE(leds, lcd) \
  { GEN_SPOOKY, lcd, \
    { FLIP_SW(FLIP_L | FLIP_UL | FLIP_UR) | FLIP_SOL(FLIP_L), 0, SPOOKY_LAMPCOLS(leds), SPOOKY_NCUSTSOLS, 0, 0, 0, 0, spooky_getSol, NULL, spooky_getMech } }
#define SPOOKY_INIT(name, kitLeds, kit, lcd, player, second, line, unity, folders, shell, loaded, leds, servo, start, width, height, ...) \
  SPOOKY_INPUT_PORTS(name) \
  static spooky_tGameData name##GameData = { SPOOKY_CORE((leds) + (kitLeds), lcd), player, unity, folders, __VA_ARGS__, leds, width, height, servo, start, shell, second, line, loaded, NULL, 0, NULL, NULL, NULL, NULL, NULL, { 0, 0, 0, 0 }, kit }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }
/* a game on the Warden whose machine starts with switches closed: those closed at rest (its trough's balls, a home
   switch), which the game asks the board for as it starts, before a table may have set them; 1 with Beetlejuice's
   snake topper on the board */
#define SPOOKY_REST_INIT(name, rest, snake, kitLeds, kit, lcd, player, second, line, unity, folders, shell, loaded, leds, servo, start, width, height, ...) \
  SPOOKY_INPUT_PORTS(name) \
  static spooky_tGameData name##GameData = { SPOOKY_CORE((leds) + (kitLeds), lcd), player, unity, folders, __VA_ARGS__, leds, width, height, servo, start, shell, second, line, loaded, NULL, 0, NULL, rest, NULL, NULL, NULL, { 0, 0, 0, snake }, kit }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }
/* a game on the Warden with a topper whose motor VPMU turns: the settings file that switches it on from the first boot,
   the motor's output, its switch and a turn's length at full level */
#define SPOOKY_TOPPER_INIT(name, first, motor, sw, turnMs, kitLeds, kit, lcd, player, second, line, unity, folders, shell, loaded, leds, servo, start, width, height, ...) \
  SPOOKY_INPUT_PORTS(name) \
  static spooky_tGameData name##GameData = { SPOOKY_CORE((leds) + (kitLeds), lcd), player, unity, folders, __VA_ARGS__, leds, width, height, servo, start, shell, second, line, loaded, NULL, 0, NULL, NULL, NULL, NULL, first, { motor, sw, turnMs, 0 }, kit }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }
/* a game on the PinHeck: its flash's title, the files it needs before its first boot, the switches closed at rest */
#define SPOOKY_PINHECK_INIT(name, title, seed, rest, kitLeds, kit, player, unity, folders, loaded, leds, width, height, ...) \
  SPOOKY_INPUT_PORTS(name) \
  static spooky_tGameData name##GameData = { SPOOKY_CORE((leds) + (kitLeds), spooky_lcd), player, unity, folders, __VA_ARGS__, leds, width, height, 0, 0, NULL, NULL, NULL, loaded, "pinheck", title, seed, rest, NULL, NULL, NULL, { 0, 0, 0, 0 }, kit }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }
/* a game on Godot (Looney Tunes): on the Warden, its engine's version, the name it opens its board by on Windows, the
   switches closed at rest */
#define SPOOKY_GODOT_INIT(name, godot, port, rest, kitLeds, kit, leds, servo, start, width, height, ...) \
  SPOOKY_INPUT_PORTS(name) \
  static spooky_tGameData name##GameData = { SPOOKY_CORE((leds) + (kitLeds), spooky_lcd), NULL, NULL, NULL, __VA_ARGS__, leds, width, height, servo, start, NULL, NULL, NULL, NULL, NULL, 0, NULL, rest, godot, port, NULL, { 0, 0, 0, 0 }, kit }; \
  static void init_##name(void) { core_gameData = &name##GameData.core; }

/*-------------------------------------------------------------------
/ Evil Dead (Spooky Pinball, 2025)
/ 129 RGB LEDs on two chains (53 + 76); 34 coils (0-23 and ten of 49-63), the flashers on outputs
/ 24-29 and 31 (30, solenoid 31: the topper's motor); seven servos on 32-38 (32 the tape deck's, a continuous
/ servo: 85 runs it, 90 stops it, 140 rewinds); the hand on the stepper. Flipper buttons: left 86
/ (EOS 52), right 80 (EOS 21), the lower playfield's flipper on the left upper button 83 (EOS 17),
/ the sling flipper on the right sling flipper button 95 or the right upper button 82 (EOS 20).
/ At rest the trough's six balls are on 66 and 13-9, the lower playfield's on 68, and the Groovy
/ drop targets (45-50, up) read active. Start 87, launch 85, coin 90.
/ The set: Spooky's 2026.10.30 update as game/code and, built on Windows, Unity 2022.3.6f1's Windows player as
/ player/windows (evildead_261030.zip, from VPMU's ROM builder). The cabinet's /game also holds the folders the game
/ writes in: audits and game_settings (it makes them when they are not there), logs (it does not),
/ media and screenshots. It caps its frames at 30 a second and loads its 2,393 voices and effects (WAV) one a frame
/ in each of two loaders: its start runs faster until it logs "Load complete, starting attract mode" (a minute
/ less; its game time does not follow the frame rate)
/ The topper: the game's own setting for it (TOPPER INSTALLED in its topper test) starts off, on the cabinet too, so
/ VPMU starts a new player's settings with it on; one who has settings switches it on there. Its motor opens and closes
/ it once a turn, 1.28 s by the game's own count (64 ticks of 20 ms, which it corrects from the turns it sees), and
/ closes switch 6 while it is down: VPMU turns it (spooky_sync_topper), and mech 18 says where it stands
/ The light kit (Spooky's own firmware out of the set): 58 RGB LEDs, the topper on lamps 390-473,
/ the speaker panel on lamps 474-545 and the cabinet's buttons on lamps 546-563
/-------------------------------------------------------------------*/
#define EVILDEAD_FIRST "game_settings/mech_settings.json={\"topperInstalled\":{\"options\":[false,true],\"increments\":0,\"which\":1," \
  "\"name\":\"TOPPER INSTALLED\",\"value_type\":\" \",\"index\":0,\"value\":true},\"filename\":\"mech_settings.json\"}"
static const spooky_tKit evildead_kit = { 58, "/dev/spookynano=code/uptest/speaker_kit.hex", "6:28:grb 4:24:grb 3:6:grb" };
SPOOKY_TOPPER_INIT(evildead, EVILDEAD_FIRST, 30, 6, 1280, 58, &evildead_kit, spooky_lcd, "code/uptest", NULL, NULL, "2022.3.6f1", "audits game_settings logs media screenshots", NULL, "Load complete, starting attract mode", 129, 32, 0, 1280, 720,
  { { 86, 80, 52, 21, 83, 82, 17, 20 }, 90, 87, 85, 81, 84, { 94, 93, 92, 91 } })
ROM_START(evildead_261030)
  ROM_REGION(0x00170000, REGION_USER1, 0)
    ROM_LOAD("game/code/version.txt", 0x00000000, 0x00000010, CRC(9783a38c) SHA1(35627d1bf41d518e9496fff3987d32e9e92a0996))
    ROM_LOAD("game/code/version_string.txt", 0x00001000, 0x00000010, CRC(9783a38c) SHA1(35627d1bf41d518e9496fff3987d32e9e92a0996))
    ROM_LOAD("game/code/uptest/main.x86_64", 0x00002000, 0x00003980, CRC(e59730bb) SHA1(8741095e3a87b4d805a9a54b14fe690fe2776d01))
    ROM_LOAD("game/code/uptest/main_Data/Managed/Assembly-CSharp.dll", 0x00006000, 0x00164c00, CRC(c92a97a1) SHA1(58aee6a6da42eba0f0e69f1ee50c9265e2f642fc))
ROM_END
CORE_GAMEDEF(evildead, 261030, "Evil Dead (2026.10.30)", 2025, "Spooky Pinball", spooky, 0)

/*-------------------------------------------------------------------
/ Scooby-Doo, Where Are You! (Spooky Pinball, 2023)
/ 119 RGB LEDs on two chains (100 + 19). Coils (the game's numbers, solenoid = coil + 1): 0, 2, 4 the
/ slingshots (middle, right, left), 1 + 3 the left flipper (hold, power), 5 + 7 the right one's, 15 and 14
/ the upper left and upper right flippers (one winding each), 6 and 12 the trap door (raise, drop), 8 the
/ auto launcher, 9 the Mystery Machine, 10 the barrel's eject, 11, 13 and 19 magnets, 16 and 17 the VUKs,
/ 18 and 20 the drop targets, 21 the knocker, 23 the shaker, 24 and 27 the spotlights (levels), 25 and
/ 26 Captain Cutler's hands. Servos on 29 (the right apron lock's gate, mech 0), 30 (Scooby's barrel,
/ mech 1) and 31 (the left apron lock's, mech 2).
/ Flipper buttons: left 86 (EOS 13), right 80 (EOS 21); each one's second stage is a switch of its own,
/ 83 (the upper left flipper, EOS 72) and 82 (the upper right one, EOS 67), so a table closes both. The
/ game swaps left and right in one of its modes: a table moves each flipper from its own power coil, on
/ (at its hold level after the stroke) for as long as the button is in.
/ At rest the trough's seven balls are on 16 and 30-25, and the trap door is down (9). Start 87,
/ launch 85, action 81, coin 90.
/ The set: Spooky's 2026.09.30.14 update as game/code/uptest (scooby_260930.zip, from VPMU's ROM builder).
/ The game writes its settings and high scores to /game/code/config, and logs. It asks the cabinet's
/ kernel which PC it is on, and takes its light shows from the set only on one it knows
/ The bookcase topper: a program of its own in the update (uptest/topper), on an upright LCD and a serial line to the
/ game. VPMU starts it with the game; its picture is display 1 (machine driver spooky2)
/ The light kit (Spooky's own firmware out of the set): 128 RGB LEDs, the topper on lamps 360-551,
/ the speaker panel on lamps 552-647 and the cabinet's buttons on lamps 648-743; the topper's third
/ (lamps 366-368) is the bookcase topper's motor: white while the bookcase is to stand open, dark for shut
/-------------------------------------------------------------------*/
static const spooky_tKit scooby_kit = { 128, "/dev/spookynano=code/uptest/speaker_kit.hex", "6:64:grb 4:32:grb 3:32:grb" };
SPOOKY_INIT(scooby, 128, &scooby_kit, spooky_lcd2, "code/uptest", "code/uptest/topper/topper", "/dev/sd_main=/dev/sd_topper", "2022.3.36f1", "code/config logs media tmp", "uname -r=5.10.0-19-amd64", NULL, 119, 29, 1, 1280, 720,
  { { 86, 80, 13, 21, 83, 82, 72, 67 }, 90, 87, 85, 81, 84, { 94, 93, 92, 91 } })
ROM_START(scooby_260930)
  ROM_REGION(0x00110000, REGION_USER1, 0)
    ROM_LOAD("game/code/uptest/version.txt", 0x00000000, 0x0000000f, CRC(e1a830ab) SHA1(8320898ba1f40816f640ec70a493a98375f6fe4c))
    ROM_LOAD("game/code/uptest/main.x86_64", 0x00002000, 0x00003980, CRC(8d09adb1) SHA1(fdeeef7bc74cd222d16ee616a0dab2936a3dbbf0))
    ROM_LOAD("game/code/uptest/main_Data/Managed/Assembly-CSharp.dll", 0x00006000, 0x000faa00, CRC(53cbee95) SHA1(f0dc2c024ac6cc3c2588760ec48d94034550e28c))
ROM_END
CORE_GAMEDEF(scooby, 260930, "Scooby-Doo, Where Are You! (2026.09.30)", 2023, "Spooky Pinball", spooky2, 0)

/*-------------------------------------------------------------------
/ Halloween (Spooky Pinball, 2019) and Ultraman: Kaiju Rumble! (Spooky Pinball, 2021)
/ One machine, two themes, on the PinHeck board (spooky_pinheck.h); the numbers are the same in both.
/ 146 RGB lamps on two chains (70 + 76). Coils (solenoid = coil + 1): 19 + 20 the left flipper (power,
/ hold), 14 + 15 the right one's, 0 + 1 the upper left one's, 2 + 3 the upper right one's; 16 and 9 the
/ slingshots (left, right); 18 the trough, 21 the auto launcher; 4 the upper drop target's reset, 6 and 7
/ the middle one's reset and knockdown, 12 and 13 the right front one's knockdown and reset, 11 the drop
/ bank's reset; 5 the middle scoop, 17 the crossover's dump, 22 the knocker, 23 the shaker. The lamp and
/ flasher bank (solenoid 51 + output): 1 the topper, 2 and 5-7 the backboard, 10 between the ramps, 11-15
/ the right inlane, right outlane, right scoop, left outlane and left inlane. Servos 0-5 (mech 0-5): the
/ left and right lifters, the upper diverter, and the figure's bottom, middle and top.
/ Flipper buttons: left 81 (EOS 49), right 80 (EOS 36), upper left 83 (EOS 4), upper right 82 (EOS 15).
/ The upper right flipper works only while the upper diverter sends the ball to it: the game takes its
/ button away while the diverter points at the ramp, as every ball starts, and gives it back when a mode
/ turns the diverter (servo 2) to the flipper. A table moves that flipper from solenoids 3 and 4, not
/ straight from its key.
/ Switches are the board's raw inputs. Closed with a ball: the trough's 65, 22-20, 16, 19, 18 (its seven
/ balls at rest), the shooter lane's 23, the rollovers and targets. Closed while empty, open with a ball: the
/ optos 66-69, 71 and 73-79 (the subways, the crossover, the top lock, the balcony, the right scoop, the
/ middle ramp, the hedges). Closed while up: the drop bank's 27-29. Closed at rest: the right subway's
/ lifter 70 and input 3, wired to nothing. The machine starts with those closed; a table keeps them so.
/ Start 87, launch 84, tilt 85, coin 56 (the game is not on free play out of the box); the menu's
/ buttons 60-63.
/ The set: Spooky's v1.19 update as game/code (halloween_119.zip, ultraman_119.zip, from VPMU's ROM
/ builder). The game writes its settings and high scores to /game itself, and logs; on its first boot it
/ takes its high scores from the update's defaults, which VPMU puts there before it starts. Its board's flash
/ names the title, as Spooky sets the board up for it
/ The light kit, the same in both: 54 RGB LEDs, the topper on lamps 441-494,
/ the speaker panel on lamps 495-566 and a third chain that breathes white by itself on lamps 567-602.
/ The cabinet puts its firmware on it and deletes the file, and the game uses the kit only from then on: VPMU keeps
/ the file from it
/-------------------------------------------------------------------*/
static const spooky_tKit halloween_kit = { 54, "/dev/ttyUSB0=code/config/speaker_kit.hex", "9:18:grb 10:24:grb 8:12:grb" };
SPOOKY_PINHECK_INIT(halloween, 0, "highscores.config=code/config/default_highscores.config", "3 27 28 29 66 67 68 69 70 71 73 74 75 76 77 78 79", 54, &halloween_kit, "code/uptest", "2022.3.36f1", "logs", NULL, 146, 1280, 720,
  { { 81, 80, 49, 36, 83, 82, 4, 15 }, 56, 87, 84, -1, 85, { 63, 62, 61, 60 } })
ROM_START(halloween_119)
  ROM_REGION(0x00100000, REGION_USER1, 0)
    ROM_LOAD("game/code/uptest/main.x86_64", 0x00000000, 0x00003980, CRC(8d09adb1) SHA1(fdeeef7bc74cd222d16ee616a0dab2936a3dbbf0))
    ROM_LOAD("game/code/uptest/main_Data/Managed/Assembly-CSharp.dll", 0x00004000, 0x000f9800, CRC(10819625) SHA1(9717d6e0c20cdf7c6e6e5d8c0fc92a5d32f5969a))
ROM_END
CORE_GAMEDEF(halloween, 119, "Halloween (v1.19)", 2019, "Spooky Pinball", spooky, 0)

static const spooky_tKit ultraman_kit = { 54, "/dev/ttyUSB0=code/config/speaker_kit.hex", "9:18:grb 10:24:grb 8:12:grb" };
SPOOKY_PINHECK_INIT(ultraman, 1, "highscores.config=code/config/default_highscores.config", "3 27 28 29 66 67 68 69 70 71 73 74 75 76 77 78 79", 54, &ultraman_kit, "code/uptest", "2022.3.36f1", "logs", NULL, 146, 1280, 720,
  { { 81, 80, 49, 36, 83, 82, 4, 15 }, 56, 87, 84, -1, 85, { 63, 62, 61, 60 } })
ROM_START(ultraman_119)
  ROM_REGION(0x00100000, REGION_USER1, 0)
    ROM_LOAD("game/code/uptest/main.x86_64", 0x00000000, 0x00003980, CRC(8d09adb1) SHA1(fdeeef7bc74cd222d16ee616a0dab2936a3dbbf0))
    ROM_LOAD("game/code/uptest/main_Data/Managed/Assembly-CSharp.dll", 0x00004000, 0x000f7200, CRC(2cf5eec5) SHA1(8848b14ea4f8166e4da5d7c08cf5275850c0e642))
ROM_END
CORE_GAMEDEF(ultraman, 119, "Ultraman: Kaiju Rumble! (v1.19)", 2021, "Spooky Pinball", spooky, 0)

/*-------------------------------------------------------------------
/ Beetlejuice (Spooky Pinball, 2024)
/ 118 RGB LEDs on two chains (21 + 97). Coils (solenoid = coil + 1): 0 and 50 the slingshots (left, right),
/ 1 + 2 the left flipper (power, hold), 55 + 53 the right one's, 63 + 61 the upper flipper's; 3 the magna-save
/ and 27 Beetlejuice's magnet (plain coils, levels); 4 Beetlejuice's kicker, 5 the knocker, 7 the shaker; 48
/ and 49 the drop targets' knockdown and reset, 51 the trough, 52 the mystery scoop, 54 the auto launcher, 56,
/ 57 and 60 the pops (bottom, top, middle), 58 the Juno scoop, 59 the lost souls' scoop, 62 the up post. Coil
/ 6 drives nothing: the game sets it up as its watchdog. Flashers on 24-26 and 28-31 (the marquee, the drop
/ targets, the coffin, the camera, the Juno scoop, the lost souls, the mystery scoop). Servos on 32-38 (mech
/ 0-6: 32 the ramp, 34 the bridge, 35 the sandworm, 38 the couch). The NOW SERVING sign is mech 17.
/ Flipper buttons: left 86 (EOS 21), right 80 (EOS 13); the upper flipper on the right upper button 82 (EOS
/ 35); the left upper button 83 has no flipper.
/ At rest the trough's six balls are on 7, 6, 5, 4, 3 and 1 (0 is its seventh place, empty; 2 its jam
/ switch). Start 87, launch 85, action 81, tilt 84, coin 90.
/ The set: Spooky's update as game/code/uptest (from VPMU's ROM builder). The game writes its settings and
/ high scores to /game/code/config, and logs, and reads its light shows from the update (/game/code/uptest/
/ lightshows). Its "Speak & Spook" snake topper is on solenoids 68-71 (head, right eye, left eye, tail). What a player
/ says to it the cabinet hears with a microphone and a program of its own; VPMU has one in its place on Windows
/ (host/spooky_listen.h, when the host lets it use the microphone). The action button answers as well, as when the
/ game has started and waits to hear its name three times (its setting SPEAK AND SPOOK)
/ The light kit (Spooky's own firmware out of the set): 54 RGB LEDs, the topper on lamps 357-428,
/ the speaker panel on lamps 429-500 and the cabinet's buttons on lamps 501-518
/-------------------------------------------------------------------*/
static const spooky_tKit beetlejuice_kit = { 54, "/dev/spookynano=code/uptest/speaker_kit.hex", "6:24:grb 4:24:grb 3:6:grb" };
SPOOKY_REST_INIT(beetlejuice, "1 3 4 5 6 7", 1, 54, &beetlejuice_kit, spooky_lcd, "code/uptest", NULL, NULL, "2022.3.36f1", "code/config logs media/lightshows tmp", NULL, NULL, 118, 32, 0, 1280, 720,
  { { 86, 80, 21, 13, 83, 82, -1, 35 }, 90, 87, 85, 81, 84, { 94, 93, 92, 91 } })
ROM_START(beetlejuice_261119)
  ROM_REGION(0x00210000, REGION_USER1, 0)
    ROM_LOAD("game/code/uptest/version.txt", 0x00000000, 0x0000000f, CRC(18990862) SHA1(2fd35d6c7ec8842881ac4bf3b4aa38e063adb800))
    ROM_LOAD("game/code/uptest/main.x86_64", 0x00002000, 0x00003980, CRC(8d09adb1) SHA1(fdeeef7bc74cd222d16ee616a0dab2936a3dbbf0))
    ROM_LOAD("game/code/uptest/main_Data/Managed/Assembly-CSharp.dll", 0x00006000, 0x00209600, CRC(b609ec0d) SHA1(701ee41eba70b3e5878018ce267c85bfd776ac93))
ROM_END
CORE_GAMEDEF(beetlejuice, 261119, "Beetlejuice (2026.11.19)", 2024, "Spooky Pinball", spooky, 0)

/*-------------------------------------------------------------------
/ Texas Chainsaw Massacre (Spooky Pinball, 2023)
/ 98 RGB LEDs on a chain of 102. 24 coils (solenoid = coil + 1); the door's magnet on 17. Servos on 42-46
/ (mech 0-4: 42 the freezer, 43 Leatherface, a continuous servo, 44 the hook, 45 the grinder, continuous, 46
/ the door; a continuous one stops at 90). Levels on 24 (the apron's lights), 25 (the playfield's), 31 (the
/ backglass) and 11 (the shaker).
/ Flipper buttons: left 86 (EOS 21), right 80 (EOS 13), upper left 83 (EOS 27), upper right 82 (EOS 35).
/ At rest the trough's seven places are full, 49 and 6-1 (7 the shooter lane), and the orbit diverter's switch
/ 43 reads active (without it the game reports the diverter stuck). Start 87, launch 85, action 81, tilt 84,
/ coin 90.
/ The set: Spooky's update as game/code (from VPMU's ROM builder): its player in uptest, its sounds and light
/ shows in assets, its defaults in config. The game writes its audits, settings and logs to /game, its
/ light settings over the set's /game/code/config/lightconfig.json (kept beside the set, as every write into
/ the set's files). It runs on Unity 2019.3, as Alice Cooper's display does
/ The light kit (Spooky's own firmware out of the set): 64 RGB LEDs, the topper on lamps 309-392,
/ the speaker panel on lamps 393-464 and the cabinet's buttons on lamps 465-500
/-------------------------------------------------------------------*/
static const spooky_tKit tcm_kit = { 64, "/dev/spookynano=code/uptest/speaker_kit.hex", "6:28:grb 4:24:grb 3:12:grb" };
SPOOKY_REST_INIT(tcm, "49 6 5 4 3 2 1 43", 0, 64, &tcm_kit, spooky_lcd, "code/uptest", NULL, NULL, "2019.3.0b10", "audits game_settings logs media settings tmp", NULL, NULL, 102, 42, 1, 1280, 720,
  { { 86, 80, 21, 13, 83, 82, 27, 35 }, 90, 87, 85, 81, 84, { 94, 93, 92, 91 } })
ROM_START(tcm_121)
  ROM_REGION(0x00140000, REGION_USER1, 0)
    ROM_LOAD("game/code/version.txt", 0x00000000, 0x00000029, CRC(131f8a5a) SHA1(4e7d686e6d9181f061e166ee0b12605185fd8368))
    ROM_LOAD("game/code/uptest/main.x86_64", 0x00001000, 0x00001880, CRC(ec1406a3) SHA1(ec3ab96ef49178d93f0d589b8f71117609cd318d))
    ROM_LOAD("game/code/uptest/main_Data/Managed/Assembly-CSharp.dll", 0x00004000, 0x00131000, CRC(8345d6ee) SHA1(1817d03bc4e7dbccee643d191cb6eaab0d4174ff))
ROM_END
CORE_GAMEDEF(tcm, 121, "Texas Chainsaw Massacre (v1.21)", 2023, "Spooky Pinball", spooky, 0)

/*-------------------------------------------------------------------
/ Looney Tunes (Spooky Pinball, 2025)
/ Made with Godot 4.1.2, on the Warden: VPMU runs Godot's official 4.1.2 release build for Windows with the update's
/ program as its main pack (godot_start, spooky_pinmame.cpp), and the board through VPMU's SerialPort extension
/ (src/fast/gd), as COM3 (the game's name for its board on Windows).
/ 104 RGB LEDs on two chains (98 + 6, the second one's from 98). 24 coils (solenoid = coil + 1): 0 and 13 the
/ slingshots, 1 + 2 the left flipper (power, hold), 8 + 10 the right one's, 16 + 23 the upper left one's, 20 + 18
/ the upper right one's; 17 the magnet, 11 the shaker, 14 the knocker. Levels on 24 (the apron's lights) and 25 (the
/ playfield's). Servos on 42-46 (mech 0-4: 42 the TNT plunger, 43 Taz, turning, 44 the lock's diverter, 45 the
/ grinder, 46 the crate's door).
/ Flipper buttons: left 86 (EOS 21), right 80 (EOS 13), upper left 83 (EOS 27), upper right 82 (EOS 35).
/ The light kit is on COM4. Its firmware is not in the update, so VPMU reads the game's commands: the topper's colour
/ is on lamps 315-317, the speaker panel's on 318-320, the cabinet's buttons' on 321-356 (12 of them, by the game's
/ numbers). The kit's own light shows, which the game asks for by number, are mech 19 (0: none, the colours count): 1
/ attract's rainbow, 18 Toon, 19 the rocket multiball, 21 the base show, 33 TNT, 34 Marvin, 36 the anvil multiball.
/ At rest the trough's seven places are full, 49 and 6-1 (7 the shooter lane), the orbit diverter's switch 43 reads
/ active, and Taz is home (59: a table opens it while servo 43 turns, once a turn). Start 87, launch 85, action 81,
/ tilt 84, coin 90.
/ The set: the update's program and version.txt under game/, as shipped, and a copy of the program's pack
/ directory (from VPMU's ROM builder, build_spooky_godot); the game writes its settings to Godot's user folder,
/ in the machine's folder below nvram
/-------------------------------------------------------------------*/
static const spooky_tKit looney_kit = { 14, "COM4=", "1 1 12" };
SPOOKY_GODOT_INIT(looney, "4.1.2", "COM3", "49 6 5 4 3 2 1 43 59", 14, &looney_kit, 104, 42, 1, 1280, 720,
  { { 86, 80, 21, 13, 83, 82, 27, 35 }, 90, 87, 85, 81, 84, { 94, 93, 92, 91 } })
ROM_START(looney_261016)
  ROM_REGION(0x00001000, REGION_USER1, 0)
    ROM_LOAD("game/version.txt", 0x00000000, 0x0000000b, CRC(54836e4f) SHA1(6a3e37b16f8c210df48cbc58e698a942224d41b6))
ROM_END
CORE_GAMEDEF(looney, 261016, "Looney Tunes (2026.10.16)", 2025, "Spooky Pinball", spooky, 0)
ROM_START(looney_261124)
  ROM_REGION(0x00001000, REGION_USER1, 0)
    ROM_LOAD("game/version.txt", 0x00000000, 0x0000000b, CRC(59939b24) SHA1(09e4c8f1ba31e30289ae47ce84303f977da40bc5))
ROM_END
CORE_CLONEDEF(looney, 261124, 261016, "Looney Tunes (2026.11.24)", 2025, "Spooky Pinball", spooky, 0)

#endif /* HAS_SPOOKY */
