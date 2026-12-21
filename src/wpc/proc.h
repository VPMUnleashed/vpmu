// license:BSD-3-Clause

#ifndef INC_PROC
#define INC_PROC

/* The P-ROC "CPU" as PinMAME's CPU interface sees it (src/cpuintrf.c): the game is a program on a PC, which
   src/proc starts as its own process, so this CPU only gives the machine its clock - the board's I/O every
   millisecond, the lamps every frame. Its bus is empty */

extern int proccpu_ICount;

void proccpu_init(void);
void proccpu_reset(void *param);
void proccpu_exit(void);
int proccpu_execute(int cycles);
unsigned proccpu_get_context(void *dst);
void proccpu_set_context(void *src);
unsigned proccpu_get_reg(int regnum);
void proccpu_set_reg(int regnum, unsigned val);
void proccpu_set_irq_line(int irqline, int state);
void proccpu_set_irq_callback(int (*callback)(int irqline));
const char *proccpu_info(void *context, int regnum);
unsigned proccpu_dasm(char *buffer, unsigned pc);

#endif
