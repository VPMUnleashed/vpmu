// license:BSD-3-Clause

#ifndef INC_SPOOKY
#define INC_SPOOKY

/* The Spooky "CPU" as PinMAME's CPU interface sees it (src/cpuintrf.c): the game is a program on a
   PC, which src/spooky starts as its own process, so this CPU only gives the machine its clock -
   the board's I/O every millisecond, the lamps every frame. Its bus is empty */

extern int spookycpu_ICount;

void spookycpu_init(void);
void spookycpu_reset(void *param);
void spookycpu_exit(void);
int spookycpu_execute(int cycles);
unsigned spookycpu_get_context(void *dst);
void spookycpu_set_context(void *src);
unsigned spookycpu_get_reg(int regnum);
void spookycpu_set_reg(int regnum, unsigned val);
void spookycpu_set_irq_line(int irqline, int state);
void spookycpu_set_irq_callback(int (*callback)(int irqline));
const char *spookycpu_info(void *context, int regnum);
unsigned spookycpu_dasm(char *buffer, unsigned pc);

#endif
