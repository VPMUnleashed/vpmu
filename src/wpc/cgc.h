// license:BSD-3-Clause

#ifndef INC_CGC
#define INC_CGC

/* The Chicago Gaming CPU as PinMAME's CPU interface sees it (src/cpuintrf.c): it runs the game
   program in src/cgc for the cycles PinMAME hands it, on its own bus - the debugger's memory views
   show nothing */

extern int cgccpu_ICount;
/* the running title's: runs the game program for `cycles` (cgcpf.c, cgccc.c, cgcfh2.c set it at
   machine init) */
extern int (*cgc_title_run)(int cycles);

void cgccpu_init(void);
void cgccpu_reset(void *param);
void cgccpu_exit(void);
int cgccpu_execute(int cycles);
unsigned cgccpu_get_context(void *dst);
void cgccpu_set_context(void *src);
unsigned cgccpu_get_reg(int regnum);
void cgccpu_set_reg(int regnum, unsigned val);
void cgccpu_set_irq_line(int irqline, int state);
void cgccpu_set_irq_callback(int (*callback)(int irqline));
const char *cgccpu_info(void *context, int regnum);
unsigned cgccpu_dasm(char *buffer, unsigned pc);

#endif
