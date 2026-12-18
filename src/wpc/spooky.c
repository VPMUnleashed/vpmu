// license:BSD-3-Clause

/************************************************************************************************
  Spooky Pinball: Evil Dead (2025)

  The game is a Unity program on a PC, with Spooky's Warden board on a serial line. It runs as it is, in a
  process of its own (src/spooky), and the board is modelled in src/spooky/spooky_warden.cpp.

  PinMAME numbers are the game's own (its switch, coil, servo and light lists):
    switches 6-95           the board's. The trough is 66, 13, 12, 11, 10, 9, 8 from its exit, 64 its jam: the
                            game starts with six balls, 66-9, and the lower playfield's own on 68. 14 and 15 the
                            shooter lanes. 45-50 the GROOVY drops, closed while down. Optos (64-79) read as the rest: closed while a ball is there
    switches 80-95          the cabinet: 80 and 86 the flippers, 82 and 83 the upper buttons, 95 the sling
                            flipper's, 81 Action, 85 Launch, 87 Start, 84 Tilt, 90 Coin, 91 Menu, 92 and 93
                            Volume Up and Down, 94 Back
    solenoids 1-32, 51-63   the coils, by the game's numbers
                            24-29 and 31 are flashers
    solenoid 64             coil 0, the lower playfield flipper's power
    solenoid 65             coil 49, the right Deadite's hold (49 is the core's own number)
    solenoids 45-48         the lower flippers as PinMAME has them: right power, right hold, left power, left hold
    lamps 1-387             the LEDs' colours: LED n's red, green and blue are lamps 3n+1, 3n+2 and 3n+3
    lamps 391, 392          the Start and Launch buttons'
    (mechs: GetMech with HandleMechanics on)
    mech 1                  the hand's place in millimetres (0 home, 260 the far end)
    mechs 32-38             the servos in degrees: 32 tape player, 33 shooter lane, 34 Linda, 35 trap door, 36
                            right ramp, 37 cabin swing, 38 target bank
  The display: the game's picture in direct colour (CORE_VIDEO). Sound: the game's, 48 kHz stereo.
************************************************************************************************/

#include "driver.h"
#include "core.h"
#include "gen.h"
#include "sndbrd.h"
#include "cpuintrf.h"
#include "spooky.h"
#include "../spooky/spooky_public.h"

#include <stdio.h>
#include <string.h>

#if HAS_SPOOKY

#define SPOOKY_CPU_HZ   1000000
#define SPOOKY_IO_HZ    1000
#define SPOOKY_LCD_W    1280
#define SPOOKY_LCD_H    720
#define SPOOKY_AUDIO_HZ 48000
#define SPOOKY_SWITCHES 96
#define SPOOKY_LEDS     129
#define SPOOKY_LAMP_START 390 /* index */
#define SPOOKY_LAMPS    392
#define SPOOKY_LAMPCOLS ((SPOOKY_LAMPS + 7) / 8 - CORE_CUSTLAMPCOL)
#define SPOOKY_CUSTSOLS 15    /* 51-65 */
#define SPOOKY_NSOLS    (CORE_FIRSTCUSTSOL - 1 + SPOOKY_CUSTSOLS)
#define SPOOKY_HOLD_MS  15    /* a closure shorter than a look, held long enough for the game's debounce */

static struct {
  int running, warned;
  UINT8 swState[SPOOKY_SWITCHES];
  UINT32 swSeen[SPOOKY_SWITCHES];
  UINT8 swHold[SPOOKY_SWITCHES];
  UINT8 sol[SPOOKY_NSOLS + 1];
  unsigned shown;
} locals;

#ifdef LIBPINMAME
extern void libpinmame_log_info(const char *format, ...);
static void spooky_log(const char *line) { libpinmame_log_info("Spooky: %s", line); }
#else
static void spooky_log(const char *line) { logerror("Spooky: %s\n", line); }
#endif

/*-------------------------------------------------
/  the CPU
/-------------------------------------------------*/
int spookycpu_ICount;
void spookycpu_init(void) {}
void spookycpu_reset(void *param) { (void)param; }
void spookycpu_exit(void) {}
int spookycpu_execute(int cycles)
{
  spookycpu_ICount = 0;
  if (locals.running) spooky_pinmame_run();
  return cycles;
}
unsigned spookycpu_get_context(void *dst) { (void)dst; return sizeof(void *); } /* cpuintrf_init_cpu() refuses none */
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
  case CPU_INFO_FAMILY: return "PC (the game runs natively)";
  case CPU_INFO_VERSION: return "1.0";
  case CPU_INFO_FILE: return __FILE__;
  case CPU_INFO_CREDITS: return "The Warden board from Pinball Asset Decryptor, (c) 2026 David Vanderburgh (MIT)";
  }
  return "";
}
unsigned spookycpu_dasm(char *buffer, unsigned pc) { (void)pc; strcpy(buffer, "???"); return 4; }

/*-------------------------------------------------
/  switches
/-------------------------------------------------*/
static volatile UINT32 spooky_swChanges[CORE_MAXSWCOL * 8];
static void spooky_swChanged(int m) { if (m >= 0 && m < CORE_MAXSWCOL * 8) spooky_swChanges[m]++; }
/* column 11 is the core's own, for the flippers it plays itself: 88-95 are in column 12 */
static int spooky_sw2m(int no) { return no < 88 ? no : no + 8; }
static int spooky_m2sw(int col, int row) { return (col < 12 ? col : col - 1) * 8 + row; }
/* lamp n <-> matrix entry n - 1; the core passes and expects matrix columns counted from 1 */
static int spooky_lamp2m(int no) { return no + 7; }
static int spooky_m2lamp(int col, int row) { return (col - 1) * 8 + row + 1; }

#define SPOOKY_COMPORTS \
  PORT_START /* 2: CORE_COREINPORT */ \
    COREPORT_BITDEF(  0x0001, IPT_COIN1,        IP_KEY_DEFAULT) \
    COREPORT_BITDEF(  0x0002, IPT_START1,       IP_KEY_DEFAULT) \
    COREPORT_BIT(     0x0004, "Launch",         KEYCODE_ENTER) \
    COREPORT_BIT(     0x0008, "Action",         KEYCODE_SPACE) \
    COREPORT_BITDEF(  0x0010, IPT_TILT,         KEYCODE_INSERT) \
    COREPORT_BIT(     0x0020, "Back",           KEYCODE_7) \
    COREPORT_BIT(     0x0040, "Volume Down",    KEYCODE_8) \
    COREPORT_BIT(     0x0080, "Volume Up",      KEYCODE_9) \
    COREPORT_BIT(     0x0100, "Menu",           KEYCODE_0)

static const UINT8 spooky_keys[] = { 90, 87, 85, 81, 84, 94, 93, 92, 91 }; /* the port's bits, in order */

static SWITCH_UPDATE(spooky)
{
  static int was;
  int i, now;
  if (!inports) return;
  /* only on a change: a table holds the same switches */
  now = inports[CORE_COREINPORT] & 0x1ff;
  for (i = 0; i < 9; i++) if ((now ^ was) & (1 << i)) core_setSw(spooky_keys[i], now & (1 << i));
  was = now;
}

/* the GROOVY drop targets' switches are made while a target stands; PinMAME has them as any drop target's,
   closed while it is down, which is what the game's switch test calls ON */
static void spooky_set_switch(int n, int closed) { spooky_pinmame_set_switch(n, n >= 45 && n <= 50 ? !closed : closed); }

static void spooky_sync_switches(void)
{
  int n;
  for (n = 0; n < SPOOKY_SWITCHES; n++) {
    const UINT32 changes = spooky_swChanges[spooky_sw2m(n)];
    const UINT8 closed = core_getSw(n) ? 1 : 0;
    if (locals.swHold[n] && --locals.swHold[n] == 0) spooky_set_switch(n, closed);
    if (closed != locals.swState[n]) {
      locals.swState[n] = closed;
      locals.swHold[n] = 0;
      spooky_set_switch(n, closed);
    } else if (changes != locals.swSeen[n] && ((changes - locals.swSeen[n]) & 1) == 0) {
      spooky_set_switch(n, !closed); /* closed and opened again between two looks */
      locals.swHold[n] = SPOOKY_HOLD_MS;
    }
    locals.swSeen[n] = changes;
  }
}

/*-------------------------------------------------
/  solenoids and lamps
/-------------------------------------------------*/
static void spooky_sync_solenoids(void)
{
  static const UINT8 flips[4] = { 9, 12, 1, 2 }; /* 45-48: right power, right hold, left power, left hold */
  UINT32 sols = 0, flip = 0;
  int n;
  for (n = 1; n <= SPOOKY_NSOLS; n++) {
    int on = 0;
    if (n <= 32 || (n >= CORE_FIRSTCUSTSOL && n <= 63)) on = spooky_pinmame_coil(n);
    else if (n >= 45 && n <= 48) on = spooky_pinmame_coil(flips[n - 45]);
    else if (n == 64) on = spooky_pinmame_coil(0);
    else if (n == 65) on = spooky_pinmame_coil(49);
    locals.sol[n] = on ? 255 : 0;
    coreGlobals.physicOutputState[CORE_MODOUT_SOL0 + n - 1].value = on ? 1.0f : 0.0f;
    if (on && n <= 32) sols |= CORE_SOLBIT(n);
    if (on && n >= 45 && n <= 48) flip |= 1u << (n - 45);
  }
  coreGlobals.solenoids = coreGlobals.pulsedSolState = sols;
  coreGlobals.solenoids2 = (coreGlobals.solenoids2 & ~(UINT32)(CORE_LLFLIPSOLBITS | CORE_LRFLIPSOLBITS)) | flip;
}

static void spooky_set_lamp(UINT8 *matrix, int i, int level)
{
  coreGlobals.physicOutputState[CORE_MODOUT_LAMP0 + i].value = level / 255.0f;
  if (level) matrix[i / 8] |= 1 << (i % 8);
}

static void spooky_sync_lamps(void)
{
  UINT8 matrix[(SPOOKY_LAMPS + 7) / 8];
  const int buttons = spooky_pinmame_button_lamps();
  int n;
  memset(matrix, 0, sizeof(matrix));
  for (n = 0; n < SPOOKY_LEDS; n++) {
    const unsigned rgb = spooky_pinmame_led(n);
    spooky_set_lamp(matrix, 3 * n, (rgb >> 16) & 0xff);
    spooky_set_lamp(matrix, 3 * n + 1, (rgb >> 8) & 0xff);
    spooky_set_lamp(matrix, 3 * n + 2, rgb & 0xff);
  }
  spooky_set_lamp(matrix, SPOOKY_LAMP_START, buttons & 1 ? 255 : 0);
  spooky_set_lamp(matrix, SPOOKY_LAMP_START + 1, buttons & 2 ? 255 : 0);
  for (n = 0; n < (int)sizeof(matrix); n++) coreGlobals.lampMatrix[n] = matrix[n];
}

static INTERRUPT_GEN(spooky_io)
{
  if (!locals.running) return;
  spooky_sync_switches();
  spooky_sync_solenoids();
}

static INTERRUPT_GEN(spooky_vblank)
{
  char reason[128];
  if (locals.running) {
    spooky_sync_lamps();
    if (!locals.warned && !spooky_pinmame_running(reason, sizeof(reason))) {
      locals.warned = 1;
      usrintf_showmessage_secs(30, "Spooky: the game program stopped: %s", reason);
      spooky_log(reason);
    }
  }
  core_updateSw(0);
}

static int spooky_getSol(int solNo) { return solNo >= 1 && solNo <= SPOOKY_NSOLS ? locals.sol[solNo] : 0; }

static int spooky_getMech(int mechNo)
{
  if (!locals.running) return 0;
  if (mechNo == 1) return spooky_pinmame_stepper();
  if (mechNo >= 32 && mechNo <= 38) {
    const int angle = spooky_pinmame_servo(mechNo);
    return angle < 0 ? 0 : angle;
  }
  return 0;
}

/*-------------------------------------------------
/  the display: the game's window, whatever its size, 1:1 from the top left
/-------------------------------------------------*/
static PINMAME_VIDEO_UPDATE(spooky_video)
{
  const unsigned char *px = NULL;
  int w = 0, h = 0, x, y;
  (void)cliprect;
  if (locals.running) locals.shown = spooky_pinmame_picture(locals.shown, &px, &w, &h);
  if (!locals.shown || !px) {
    struct rectangle r;
    r.min_x = layout->left; r.max_x = layout->left + SPOOKY_LCD_W - 1;
    r.min_y = layout->top; r.max_y = layout->top + SPOOKY_LCD_H - 1;
    fillbitmap(bitmap, 0, &r);
    return;
  }
  for (y = 0; y < h && y < SPOOKY_LCD_H && layout->top + y < bitmap->height; y++) {
    const unsigned char *src = px + (size_t)y * w * 4;
    if (bitmap->depth == 32) {
      UINT32 *line = (UINT32 *)bitmap->line[layout->top + y] + layout->left;
      for (x = 0; x < w && x < SPOOKY_LCD_W && layout->left + x < bitmap->width; x++, src += 4)
        line[x] = ((UINT32)src[2] << 16) | ((UINT32)src[1] << 8) | src[0];
    } else {
      UINT16 *line = (UINT16 *)bitmap->line[layout->top + y] + layout->left;
      for (x = 0; x < w && x < SPOOKY_LCD_W && layout->left + x < bitmap->width; x++, src += 4)
        line[x] = (UINT16)(((src[2] >> 3) << 10) | ((src[1] >> 3) << 5) | (src[0] >> 3));
    }
  }
}

static core_tLCDLayout spooky_disp[] = {
  { 0, 0, SPOOKY_LCD_H, SPOOKY_LCD_W, CORE_VIDEO, (genf *)spooky_video, NULL },
  { 0 }
};

/*-------------------------------------------------
/  sound: a FIFO that starts playing once 1/30 s is waiting
/-------------------------------------------------*/
#define SPOOKY_FIFO 16384 /* stereo frames */
static struct { INT16 s[2 * SPOOKY_FIFO]; int head, count, primed; INT16 last[2]; } fifo;
static int spooky_stream = -1;

static void spooky_snd_update(int num, INT16 **buffer, int length)
{
  static INT16 tmp[2 * 1024];
  int i;
  (void)num;
  while (locals.running && fifo.count < SPOOKY_FIFO) {
    const int room = SPOOKY_FIFO - fifo.count, want = room > 1024 ? 1024 : room;
    const int n = (int)spooky_pinmame_sound(tmp, (unsigned)want);
    for (i = 0; i < n; i++) {
      const int at = (fifo.head + fifo.count + i) % SPOOKY_FIFO;
      fifo.s[2 * at] = tmp[2 * i];
      fifo.s[2 * at + 1] = tmp[2 * i + 1];
    }
    fifo.count += n;
    if (n < want) break;
  }
  if (fifo.count > SPOOKY_AUDIO_HZ / 6) { /* the two clocks drift apart: never more than 1/6 s late */
    const int skip = fifo.count - SPOOKY_AUDIO_HZ / 15;
    fifo.head = (fifo.head + skip) % SPOOKY_FIFO;
    fifo.count -= skip;
  }
  if (!fifo.primed && fifo.count >= length + SPOOKY_AUDIO_HZ / 30) fifo.primed = 1;
  for (i = 0; i < length; i++) {
    if (fifo.primed && fifo.count) {
      fifo.last[0] = fifo.s[2 * fifo.head];
      fifo.last[1] = fifo.s[2 * fifo.head + 1];
      fifo.head = (fifo.head + 1) % SPOOKY_FIFO;
      fifo.count--;
    } else
      fifo.primed = 0;
    buffer[0][i] = fifo.last[0];
    buffer[1][i] = fifo.last[1];
  }
}

static int spooky_sh_start(const struct MachineSound *msound)
{
  const char *names[] = { "Spooky Left", "Spooky Right" };
  const int vol[2] = { MIXER(100, MIXER_PAN_LEFT), MIXER(100, MIXER_PAN_RIGHT) };
  (void)msound;
  spooky_stream = stream_init_multi(2, names, vol, SPOOKY_AUDIO_HZ, 0, spooky_snd_update);
  return spooky_stream < 0;
}
static void spooky_sh_stop(void) { spooky_stream = -1; }
static struct CustomSound_interface spooky_sndInt = { spooky_sh_start, spooky_sh_stop, 0 };

/*-------------------------------------------------
/  start and stop
/-------------------------------------------------*/
static int spooky_find_set(char *path, int size) /* the set is a folder: the player opens its files itself */
{
  const char *set = Machine->gamedrv->name;
  int i, n = osd_get_path_count(FILETYPE_ROM);
  for (i = 0; i < n; i++)
    if (osd_get_path_info(FILETYPE_ROM, i, set) == PATH_IS_DIRECTORY && !osd_get_full_path(FILETYPE_ROM, i, set, path, size)) return 1;
  return 0;
}

static MACHINE_INIT(spooky)
{
  static char set[1024], game[1024];
  char error[256];
  int n;
  memset(&locals, 0, sizeof(locals));
  memset(&fifo, 0, sizeof(fifo));
  spooky_pinmame_set_log(spooky_log);
  if (!spooky_find_set(set, sizeof(set))) {
    usrintf_showmessage_secs(30, "Spooky: the set's folder %s is not on the ROM path", Machine->gamedrv->name);
    spooky_log("the set's folder is not on the ROM path");
    return;
  }
  /* the settings, audits and scores: files the game writes itself, in a folder of PinMAME's NVRAM path */
  if (osd_get_full_path(FILETYPE_NVRAM, 0, Machine->gamedrv->name, game, sizeof(game))) {
    spooky_log("no NVRAM path");
    return;
  }
  if (!spooky_pinmame_start(set, game, error, sizeof(error))) {
    usrintf_showmessage_secs(30, "Spooky: the game does not start: %s", error);
    spooky_log(error);
    return;
  }
  locals.running = 1;
  for (n = 0; n < SPOOKY_SWITCHES; n++) {
    locals.swState[n] = core_getSw(n) ? 1 : 0;
    locals.swSeen[n] = spooky_swChanges[spooky_sw2m(n)];
    spooky_set_switch(n, locals.swState[n]);
  }
  core_swChangedHook = spooky_swChanged;
  coreGlobals.nLamps = SPOOKY_LAMPS;
  coreGlobals.nSolenoids = SPOOKY_NSOLS;
  core_set_pwm_output_type(CORE_MODOUT_LAMP0, coreGlobals.nLamps, CORE_MODOUT_NONE);
  core_set_pwm_output_type(CORE_MODOUT_SOL0, coreGlobals.nSolenoids, CORE_MODOUT_NONE);
}

static MACHINE_STOP(spooky)
{
  locals.running = 0;
  core_swChangedHook = NULL;
  spooky_pinmame_stop();
}

static MEMORY_READ32_START(spooky_readmem)
  { 0x00000000, 0x00000003, MRA32_NOP },
MEMORY_END

static MEMORY_WRITE32_START(spooky_writemem)
  { 0x00000000, 0x00000003, MWA32_NOP },
MEMORY_END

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
  MDRV_SOUND_ADD(CUSTOM, spooky_sndInt)
  MDRV_SOUND_ATTRIBUTES(SOUND_SUPPORTS_STEREO)
  MDRV_SCREEN_SIZE(SPOOKY_LCD_W, SPOOKY_LCD_H)
  MDRV_VISIBLE_AREA(0, SPOOKY_LCD_W - 1, 0, SPOOKY_LCD_H - 1)
  MDRV_VIDEO_ATTRIBUTES(VIDEO_TYPE_RASTER | VIDEO_RGB_DIRECT)
MACHINE_DRIVER_END

INPUT_PORTS_START(evildead)
  CORE_PORTS
  SPOOKY_COMPORTS
INPUT_PORTS_END

static core_tGameData evildeadGameData = {
  GEN_SPOOKY, spooky_disp,
  { 0, 1, SPOOKY_LAMPCOLS, SPOOKY_CUSTSOLS, 0, 0, 0, 0, spooky_getSol, NULL, spooky_getMech }
};
static void init_evildead(void) { core_gameData = &evildeadGameData; }

/*-------------------------------------------------------------------
/ Evil Dead (Spooky Pinball, 2025) - code 2026.10.30
/ The set is the folder evildead_261030/: uptest/ (the game, with the Windows player and libraries of its Unity
/ version, 2022.3.6f1) and assets/ (its films, sounds and light shows). The ROM is the game's own code
/-------------------------------------------------------------------*/
ROM_START(evildead_261030)
  ROM_REGION(0x00165000, REGION_USER1, 0)
    ROM_LOAD("uptest/main_Data/Managed/Assembly-CSharp.dll", 0x00000000, 0x00164c00, CRC(c92a97a1) SHA1(58aee6a6da42eba0f0e69f1ee50c9265e2f642fc))
ROM_END
CORE_GAMEDEF(evildead, 261030, "Evil Dead (2026.10.30)", 2025, "Spooky Pinball", spooky, 0)

#endif /* HAS_SPOOKY */
