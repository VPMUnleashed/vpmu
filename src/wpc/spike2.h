// license:BSD-3-Clause

#ifndef INC_SPIKE2
#define INC_SPIKE2

/* The Spike 2 CPU as PinMAME's CPU interface sees it (src/cpuintrf.c): it runs the game program
   in src/spike2 for the cycles PinMAME hands it, on its own bus - the debugger's memory views
   show nothing */

extern int spike2cpu_ICount;

void spike2cpu_init(void);
void spike2cpu_reset(void *param);
void spike2cpu_exit(void);
int spike2cpu_execute(int cycles);
unsigned spike2cpu_get_context(void *dst);
void spike2cpu_set_context(void *src);
unsigned spike2cpu_get_reg(int regnum);
void spike2cpu_set_reg(int regnum, unsigned val);
void spike2cpu_set_irq_line(int irqline, int state);
void spike2cpu_set_irq_callback(int (*callback)(int irqline));
const char *spike2cpu_info(void *context, int regnum);
unsigned spike2cpu_dasm(char *buffer, unsigned pc);

#endif
