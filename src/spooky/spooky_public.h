/* license:BSD-3-Clause */
#ifndef INC_SPOOKY_PUBLIC
#define INC_SPOOKY_PUBLIC

/* The C contract between the Spooky subsystem (src/spooky) and its PinMAME driver (src/wpc/spooky.c) */

#ifdef __cplusplus
extern "C" {
#endif

void spooky_pinmame_set_log(void (*log)(const char *line));
/* set: the game's folder, with uptest/ (UnityPlayer.dll, main_Data) and assets/ in it. game: where it keeps its
   settings, audits and scores; made if it is not there */
int spooky_pinmame_start(const char *set, const char *game, char *error, unsigned error_size);
void spooky_pinmame_stop(void);
void spooky_pinmame_run(void);                       /* moves the board: about every millisecond */
int spooky_pinmame_running(char *reason, unsigned size);

void spooky_pinmame_set_switch(int n, int on);       /* 1: what the game calls active */
int spooky_pinmame_coil(int n);                      /* 1 while it is driven; a pulse lasts 80 ms */
unsigned spooky_pinmame_led(int n);                  /* 0xRRGGBB */
int spooky_pinmame_servo(int n);                     /* degrees, -1 until the game sets it */
int spooky_pinmame_stepper(void);                    /* millimetres */
int spooky_pinmame_button_lamps(void);               /* 1 Start, 2 Launch */

/* the newest picture when there is one after `have`: BGRA, rows top down. Returns the number of the newest */
unsigned spooky_pinmame_picture(unsigned have, const unsigned char **pixels, int *width, int *height);
unsigned spooky_pinmame_sound(short *stereo, unsigned frames); /* 48 kHz */

#ifdef __cplusplus
}
#endif
#endif
