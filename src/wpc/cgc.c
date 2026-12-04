// license:BSD-3-Clause

/************************************************************************************************
  The Chicago Gaming subsystem's CPU, as PinMAME's CPU interface (src/cpuintrf.c) sees it, shared by
  the titles on it: Pulp Fiction (cgcpf.c), Cactus Canyon (cgccc.c) and FunHouse 2.0 (cgcfh2.c). It
  runs the game program in src/cgc for the cycles PinMAME hands it, through the running title's
  cgc_title_run; the program keeps its own memory, so the debugger's views show nothing.
************************************************************************************************/

#include "driver.h"
#include "cpuintrf.h"
#include "cgc.h"
#include <string.h>

#if HAS_CGC

int cgccpu_ICount;
int (*cgc_title_run)(int cycles);

void cgccpu_init(void) {}
void cgccpu_reset(void *param) { (void)param; }
void cgccpu_exit(void) { cgc_title_run = NULL; }

int cgccpu_execute(int cycles)
{
  cgccpu_ICount = cycles;
  if (cgc_title_run) cgc_title_run(cycles);
  cgccpu_ICount = 0;
  return cycles;
}

/* cpuintrf_init_cpu() refuses a CPU without a context, though this one keeps its own */
unsigned cgccpu_get_context(void *dst) { (void)dst; return sizeof(void *); }
void cgccpu_set_context(void *src) { (void)src; }
unsigned cgccpu_get_reg(int regnum) { (void)regnum; return 0; }
void cgccpu_set_reg(int regnum, unsigned val) { (void)regnum; (void)val; }
void cgccpu_set_irq_line(int irqline, int state) { (void)irqline; (void)state; }
void cgccpu_set_irq_callback(int (*callback)(int irqline)) { (void)callback; }

const char *cgccpu_info(void *context, int regnum)
{
  (void)context;
  switch (regnum) {
  case CPU_INFO_NAME: return "Chicago Gaming";
  case CPU_INFO_FAMILY: return "ARM Linux (ARMv7-A, ARMv8-A AArch32)";
  case CPU_INFO_VERSION: return "1.1";
  case CPU_INFO_FILE: return __FILE__;
  case CPU_INFO_CREDITS: return "dynarmic; Linux at the system-call level";
  }
  return "";
}

unsigned cgccpu_dasm(char *buffer, unsigned pc) { (void)pc; strcpy(buffer, "???"); return 4; }

#endif /* HAS_CGC */
