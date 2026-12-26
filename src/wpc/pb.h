// license:BSD-3-Clause

#ifndef INC_PB
#define INC_PB

/* The Pinball Brothers "CPU" as PinMAME's CPU interface sees it (src/cpuintrf.c): the game is a program on a PC,
   which src/pb starts as its own process, so this CPU only gives the machine its clock - the boards' I/O every
   millisecond, the lamps every frame. Its bus is empty */

extern int pbcpu_ICount;

void pbcpu_init(void);
void pbcpu_reset(void *param);
void pbcpu_exit(void);
int pbcpu_execute(int cycles);
unsigned pbcpu_get_context(void *dst);
void pbcpu_set_context(void *src);
unsigned pbcpu_get_reg(int regnum);
void pbcpu_set_reg(int regnum, unsigned val);
void pbcpu_set_irq_line(int irqline, int state);
void pbcpu_set_irq_callback(int (*callback)(int irqline));
const char *pbcpu_info(void *context, int regnum);
unsigned pbcpu_dasm(char *buffer, unsigned pc);

#endif
