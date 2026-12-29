// license:BSD-3-Clause

// VPMU's P-ROC subsystem - the original game that a game's menu offers, played on VPX's own PinMAME.
//
// Bride of Pinbot 2.0's menu also offers the 1991 game, The Machine: Bride of Pinbot. On the cabinet the 2.0 game then
// lets go of the board and runs the maker's PinMAME, a Windows program, which drives the same board until Start has
// been held for a while. Where that program does not run, the PinMAME plugin VPX has loaded beside VPMU plays the ROM:
//
//   the game's process   asks on the board's link (proc_link.h) and waits there, as it waits for the maker's program
//   VPMU                 asks the PinMAME plugin to run the ROM, over VPX's plugin messages (CTLPI_RUN_CMD)
//   while it plays       the machine's switches go to it, and the machine shows its coils, lamps, helmet and GI: both
//                        sides number them as WPC does. Its sound goes from the plugin to VPX, its display as segments
//                        to the game's process, whose menu draws them on the machine's own display
//   it ends              when Start is held (the maker's exitButtonHoldTime), or is pressed with both flipper buttons:
//                        CTLPI_RUN_STOP, the game's process gets its answer, and the menu is back
//
// The plugin messages may only be sent on the host's main thread (RunOnMainThread). The machine's thread reads and
// writes the plugin's states, which any thread may.

#ifndef INC_PROC_ORIGINAL
#define INC_PROC_ORIGINAL

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*proc_original_log_fn)(const char *line);
typedef int (*proc_original_switch_fn)(int number);   /* a WPC switch number: 1 while the table has it active */

/* at the machine's start: its log, its switches, and the numbers of Start and the two flipper buttons (-1: none) */
void proc_original_setup(proc_original_log_fn log, proc_original_switch_fn get_switch, int start, int flip_l, int flip_r);
/* every millisecond, on the machine's thread: starts what the game asked for and ends it. 1 while it plays */
int proc_original_poll(double now_ms);
/* while it plays: a switch that moved */
void proc_original_switch(int number, int active);
/* while it plays, its outputs: solenoid 1-64 (VPinMAME's numbers), entry 0-79 of the lamp matrix and GI string 0-4,
   each 0-1; and the GI string as WPC's 0-8 */
float proc_original_solenoid(int number);
float proc_original_lamp(int entry);
float proc_original_gi(int string);
int proc_original_gi_wpc(int string);
/* the machine stops: so does the game, as soon as the host's main thread gets to it */
void proc_original_stop(void);
/* on the host's main thread, before the plugin goes: stops it now */
void proc_original_detach(void);

#ifdef __cplusplus
}
#endif

#endif
