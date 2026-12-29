// license:BSD-3-Clause

// VPMU's ELF host - GNU Pth (libpth.so.20), also as pthsem builds it (libpthsem.so.20), for a program whose tasks are Pth threads
// (Pinball Brothers' pinprog: its rules run as Pth threads beside its pthreads io and rtt).
//
// Pth is cooperative: its threads take turns on one system thread and change only inside its calls (yield, nap,
// exit). Here each Pth thread is a fiber of the system thread that called pth_init; at a switch the next ready
// thread runs, in turn after the current one, and when none is ready the system thread sleeps until the nearest
// nap ends. The image's pthsem switches with swapcontext and waits in select(); this stands in for it whole.
// Each Pth thread keeps its own errno, as Pth's own switch does. Its priority is kept (pth_attr_set) but the order
// does not use it yet: round robin was enough for Alien's attract mode (60 s, its own tick at 1000/s).
// A Pth thread's stack is committed whole (Linux code does not probe its stack), at least 256 KB.
// pth_time returns a pth_time_t (two longs) in rax:rdx, which a thunk cannot: it is elf_pth_time (elf_pth_time.asm).

#include "elf_host.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <vector>

extern "C" void elf_fpu_init();
extern "C" void elf_pth_time();

namespace elf_host {

namespace {

enum { READY, NAPPING, DEAD };
enum { ATTR_PRIO, ATTR_NAME, ATTR_JOINABLE, ATTR_CANCEL_STATE, ATTR_STACK_SIZE, ATTR_STACK_ADDR }; // pth.h
constexpr size_t k_min_stack = 256 * 1024;

struct pattr { int prio = 0; char name[40] = "unknown"; int joinable = 1; unsigned cancel = 0; size_t stack = 64 * 1024; };
struct ptask {
	void *fiber = nullptr;
	const void *fn = nullptr;
	void *arg = nullptr;
	int state = READY;
	uint64_t wake = 0;
	int prio = 0;
	int err = 0;
	char name[40] = {};
};

// Each Pth thread's record lives as long as the process, so a new thread never has the pth_t of one that ended
// (the game keeps its own table of them). A dead thread's place in the turn is reused once its fiber is gone.
//
// Pth's calls also come from threads that are not Pth's: pinprog's io thread runs a switch's handler itself, and
// that spawns and aborts Pth threads. So g_lock guards the table and the states, and only the scheduler, on the Pth
// thread, deletes a fiber, never the one it stands on: a thread that has ended still runs the scheduler, and sleeps
// in it, on its own stack until another is ready.
SRWLOCK g_lock = SRWLOCK_INIT;
struct locked {
	locked() { AcquireSRWLockExclusive(&g_lock); }
	~locked() { ReleaseSRWLockExclusive(&g_lock); }
};
std::vector<ptask *> g_tasks;
size_t g_cur = 0;
DWORD g_tid = 0;
std::atomic<uint64_t> g_switches{ 0 }, g_spawns{ 0 };

bool on_pth_thread()
{
	if (GetCurrentThreadId() == g_tid) return true;
	static std::atomic<bool> said{ false };
	if (!said.exchange(true)) log("[pth] a Pth call from a thread that is not Pth's (thread %lu): done without a switch", GetCurrentThreadId());
	return false;
}

void sleep_ns(uint64_t ns)
{
	thread_local HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
	LARGE_INTEGER due;
	due.QuadPart = -int64_t(std::max<uint64_t>(ns / 100, 1));
	SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0);
	WaitForSingleObject(timer, INFINITE);
}

// the next ready Pth thread runs; returns when this one is chosen again
void schedule()
{
	for (;;) {
		const uint64_t now = now_ns_monotonic();
		uint64_t earliest = UINT64_MAX;
		ptask *me = nullptr, *next = nullptr;
		{
			locked l;
			me = g_tasks[g_cur];
			const size_t n = g_tasks.size();
			for (size_t k = 1; k <= n && !next; k++) {
				const size_t i = (g_cur + k) % n;
				ptask *t = g_tasks[i];
				if (t->state == DEAD) {
					if (i && i != g_cur && t->fiber) { DeleteFiber(t->fiber); t->fiber = nullptr; }
					continue;
				}
				if (t->state == NAPPING) {
					if (t->wake > now) { earliest = std::min(earliest, t->wake); continue; }
					t->state = READY;
				}
				next = t;
				g_cur = i;
			}
		}
		if (next == me) return;
		if (next) {
			me->err = linux_errno();
			g_switches++;
			SwitchToFiber(next->fiber);
			linux_errno() = me->err;
			return;
		}
		if (earliest == UINT64_MAX) {
			log("[pth] every Pth thread has ended");
			exit_program(0);
		}
		sleep_ns(earliest - now);
	}
}

void WINAPI fiber_main(void *p)
{
	ptask *t = static_cast<ptask *>(p);
	elf_fpu_init();
	linux_errno() = 0;
	call(t->fn, { uint64_t(t->arg) });
	{ locked l; t->state = DEAD; }
	schedule();
	for (;;) Sleep(INFINITE); // never chosen again
}

int pth_init_()
{
	if (!g_tasks.empty()) return 1;
	g_tid = GetCurrentThreadId();
	auto *m = new ptask;
	strcpy(m->name, "main");
	m->fiber = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH);
	if (!m->fiber) { log("[pth] pth_init: no fiber for the main thread (%lu)", GetLastError()); return 0; }
	g_tasks.push_back(m);
	g_cur = 0;
	log("[pth] pth_init on thread %lu", g_tid);
	return 1;
}
void *pth_attr_new_() { return new pattr; }
int pth_attr_destroy_(pattr *a) { delete a; return 1; }
int pth_attr_set_(pattr *a, int field, sysv_va *v)
{
	if (!a) return 0;
	switch (field) {
	case ATTR_PRIO: a->prio = int(va_u64(v)); break;
	case ATTR_NAME: { const char *s = reinterpret_cast<const char *>(va_u64(v)); snprintf(a->name, sizeof a->name, "%s", s ? s : ""); break; }
	case ATTR_JOINABLE: a->joinable = int(va_u64(v)); break;
	case ATTR_CANCEL_STATE: a->cancel = unsigned(va_u64(v)); break;
	case ATTR_STACK_SIZE: a->stack = size_t(uint32_t(va_u64(v))); break;
	default: log("[pth] pth_attr_set: field %d not done", field); return 0;
	}
	return 1;
}
void *pth_spawn_(const pattr *a, const void *fn, void *arg)
{
	if (g_tasks.empty() && !pth_init_()) return nullptr;
	const size_t stack = std::max(a ? a->stack : size_t(64 * 1024), k_min_stack);
	auto *t = new ptask;
	t->fn = fn;
	t->arg = arg;
	t->prio = a ? a->prio : 0;
	snprintf(t->name, sizeof t->name, "%s", a ? a->name : "unknown");
	t->fiber = CreateFiberEx(stack, stack, FIBER_FLAG_FLOAT_SWITCH, fiber_main, t);
	if (!t->fiber) { log("[pth] pth_spawn: no fiber (%lu)", GetLastError()); delete t; return nullptr; }
	{
		locked l;
		size_t slot = 1;
		while (slot < g_tasks.size() && (g_tasks[slot]->state != DEAD || g_tasks[slot]->fiber)) slot++;
		if (slot >= g_tasks.size()) g_tasks.push_back(t);
		else g_tasks[slot] = t;
	}
	if (++g_spawns <= 16) log("[pth] spawn \"%s\" at %p, priority %d, %zu KB stack", t->name, fn, t->prio, stack >> 10);
	return t;
}
void *pth_self_() { locked l; return g_tasks.empty() ? nullptr : g_tasks[g_cur]; }
int pth_yield_(void *)
{
	if (!g_tasks.empty() && on_pth_thread()) schedule();
	else SwitchToThread();
	return 1;
}
// pth_nap(pth_time_t): its two longs come in two registers
int pth_nap_(int64_t sec, int64_t usec)
{
	const uint64_t ns = uint64_t(std::max<int64_t>(sec, 0)) * 1000000000 + uint64_t(std::max<int64_t>(usec, 0)) * 1000;
	if (g_tasks.empty() || !on_pth_thread()) { sleep_ns(ns); return 1; }
	{
		locked l;
		ptask *me = g_tasks[g_cur];
		me->wake = now_ns_monotonic() + ns;
		if (me->state != DEAD) me->state = NAPPING; // aborted meanwhile by another thread: it stays ended
	}
	schedule();
	return 1;
}
void pth_exit_(void *)
{
	if (g_tasks.empty() || !on_pth_thread()) { log("[pth] pth_exit outside Pth"); exit_program(0); }
	{ locked l; g_tasks[g_cur]->state = DEAD; }
	schedule();
	for (;;) Sleep(INFINITE);
}
int pth_abort_(ptask *t)
{
	if (!t) return 0;
	bool self;
	{
		locked l;
		t->state = DEAD;
		self = !g_tasks.empty() && t == g_tasks[g_cur] && GetCurrentThreadId() == g_tid;
	}
	if (self) schedule();
	return 1;
}

} // namespace

uint64_t pthsem_switches() { return g_switches; }

void register_pthsem()
{
#define S(n, f, sig) { n, reinterpret_cast<void *>(&f), sig }
	static const fn_entry fns[] = {
		S("pth_init", pth_init_, "i:"),
		S("pth_attr_new", pth_attr_new_, "p:"),
		S("pth_attr_destroy", pth_attr_destroy_, "i:p"),
		S("pth_attr_set", pth_attr_set_, "i:pi."),
		S("pth_spawn", pth_spawn_, "p:ppp"),
		S("pth_self", pth_self_, "p:"),
		S("pth_yield", pth_yield_, "i:p"),
		S("pth_nap", pth_nap_, "i:ii"),
		S("pth_exit", pth_exit_, "v:p"),
		S("pth_abort", pth_abort_, "i:p"),
		{ "pth_time", reinterpret_cast<void *>(&elf_pth_time), nullptr },
	};
#undef S
	provide("libpthsem.so.20", fns, sizeof fns / sizeof fns[0]);
	provide("libpth.so.20", fns, sizeof fns / sizeof fns[0]);   // GNU Pth itself (Predator's): the same calls
}

} // namespace elf_host
