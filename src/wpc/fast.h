// license:BSD-3-Clause

#ifndef INC_FAST
#define INC_FAST

/* The FAST "CPU" as PinMAME's CPU interface sees it (src/cpuintrf.c): the game is a program on a PC, which
   src/fast starts as its own process, so this CPU only gives the machine its clock - the board's I/O every
   millisecond, the lamps every frame. Its bus is empty */

extern int fastcpu_ICount;

void fastcpu_init(void);
void fastcpu_reset(void *param);
void fastcpu_exit(void);
int fastcpu_execute(int cycles);
unsigned fastcpu_get_context(void *dst);
void fastcpu_set_context(void *src);
unsigned fastcpu_get_reg(int regnum);
void fastcpu_set_reg(int regnum, unsigned val);
void fastcpu_set_irq_line(int irqline, int state);
void fastcpu_set_irq_callback(int (*callback)(int irqline));
const char *fastcpu_info(void *context, int regnum);
unsigned fastcpu_dasm(char *buffer, unsigned pc);

#endif
