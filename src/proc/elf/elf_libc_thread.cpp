// license:BSD-3-Clause

// VPMU's ELF host - threads (Windows threads with their whole stacks committed: Linux code does not probe its
// stack), glibc's pthread objects in their own sizes (zero-filled is an unlocked mutex, an empty condition, as with
// glibc's initialisers; a mutex's kind stays at offset 16, where PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP puts it),
// semaphores, sleeps, futexes (WaitOnAddress), signals (kept, never raised by the system) and the process calls.

#include "elf_host.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "../../vpmu_common/vpmu_sleep.h"   // sleeps to half a millisecond

#pragma comment(lib, "synchronization.lib")

extern "C" void elf_fpu_init();

namespace elf_host {

namespace {

struct lts { int64_t sec, nsec; };

int64_t realtime_ns_now()
{
	FILETIME ft;
	GetSystemTimePreciseAsFileTime(&ft);
	return int64_t(((uint64_t(ft.dwHighDateTime) << 32 | ft.dwLowDateTime) - 116444736000000000ull) * 100);
}

// milliseconds from now to an absolute time of clock clk (0 realtime, else monotonic), at least 0
DWORD ms_until(const lts *abs, int clk)
{
	const int64_t target = abs->sec * 1000000000 + abs->nsec;
	const int64_t now = clk == 0 ? realtime_ns_now() : int64_t(now_ns_monotonic());
	const int64_t d = target - now;
	if (d <= 0) return 0;
	const int64_t ms = (d + 999999) / 1000000;
	return ms > 0x7ffffff0 ? 0x7ffffff0 : DWORD(ms);
}

// ---- threads

struct lthread {
	HANDLE h = nullptr;
	DWORD id = 0;
	const void *fn = nullptr;
	void *arg = nullptr;
	uint64_t result = 0;
	std::atomic<bool> detached{ false }, finished{ false }, cancel{ false };
	bool ours = false, no_cancel = false;
};

thread_local lthread *t_self = nullptr;
constexpr int k_keys = 1024;
struct key_slot { std::atomic<bool> used{ false }; const void *dtor = nullptr; };
key_slot g_keys[k_keys];
thread_local void *t_values[k_keys];

lthread *self()
{
	if (!t_self) {
		t_self = new lthread;
		t_self->id = GetCurrentThreadId();
		DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &t_self->h, 0, FALSE, DUPLICATE_SAME_ACCESS);
	}
	return t_self;
}

void run_key_destructors()
{
	for (int round = 0; round < 4; round++) {
		bool any = false;
		for (int k = 0; k < k_keys; k++) {
			void *v = t_values[k];
			if (!v || !g_keys[k].used || !g_keys[k].dtor) continue;
			t_values[k] = nullptr;
			call(g_keys[k].dtor, { uint64_t(v) });
			any = true;
		}
		if (!any) break;
	}
}

} // namespace

// A Linux thread starts on freshly mapped pages, all zero; ours starts below whatever Windows' thread start and the
// host's own code left there, and that changes with every build of the host. Programs that read a local before
// writing it then work or fail by luck: one game's program tests a "failed" flag it never sets in its P-ROC thread's
// first frame, so one host saw the P-ROC as missing and reconnected every second. Zero what the first frames will use
// (64 KB, at most a quarter of what is left of this stack). VPMU_ELF_STACK_ZERO=0 leaves the stack as it is.
__declspec(noinline) void zero_stack_below()
{
	static const bool off = getenv("VPMU_ELF_STACK_ZERO") && !strcmp(getenv("VPMU_ELF_STACK_ZERO"), "0");
	if (off) return;
	ULONG_PTR lo = 0, hi = 0;
	GetCurrentThreadStackLimits(&lo, &hi);
	const uintptr_t here = uintptr_t(&lo);
	const size_t n = std::min<size_t>(size_t(64) << 10, (here - lo) / 4) & ~size_t(15);
	SecureZeroMemory(_alloca(n), n);
}

namespace {

DWORD WINAPI thread_main(void *p)
{
	lthread *t = static_cast<lthread *>(p);
	t_self = t;
	elf_fpu_init();
	thread_starts();
	zero_stack_below();
	t->result = call(t->fn, { uint64_t(t->arg) });
	run_key_destructors();
	run_thread_exit_handlers();
	t->finished = true;
	if (t->detached) { CloseHandle(t->h); delete t; }
	return 0;
}

struct lattr { int detach; int pad; uint64_t stack; uint64_t set; uint64_t rest[4]; };
static_assert(sizeof(lattr) == 56, "pthread_attr_t");

int p_attr_init(lattr *a) { memset(a, 0, sizeof *a); a->set = 1; return 0; }
int p_attr_destroy(lattr *) { return 0; }
int p_attr_setdetachstate(lattr *a, int d) { a->detach = d; return 0; }
int p_attr_getdetachstate(const lattr *a, int *d) { *d = a->detach; return 0; }
int p_attr_setstacksize(lattr *a, size_t s) { if (s < 16384) return L_EINVAL; a->stack = s; return 0; }
int p_attr_ok(lattr *, int) { return 0; }

int p_create(uint64_t *out, const lattr *attr, const void *fn, void *arg)
{
	lthread *t = new lthread;
	t->fn = fn;
	t->arg = arg;
	t->ours = true;
	size_t stack = attr && attr->stack ? size_t(attr->stack) : size_t(8) << 20;
	stack = (stack + 0xffff) & ~size_t(0xffff);
	const bool detach = attr && attr->detach == 1;
	t->detached = detach;
	t->h = CreateThread(nullptr, stack, thread_main, t, CREATE_SUSPENDED, &t->id);
	if (!t->h) { delete t; return L_EAGAIN; }
	*out = uint64_t(t);
	ResumeThread(t->h);
	return 0;
}
int p_join(uint64_t th, void **ret)
{
	lthread *t = reinterpret_cast<lthread *>(th);
	if (t == t_self) return L_EDEADLK;
	WaitForSingleObject(t->h, INFINITE);
	if (ret) *ret = reinterpret_cast<void *>(t->result);
	CloseHandle(t->h);
	delete t;
	return 0;
}
int p_detach(uint64_t th)
{
	lthread *t = reinterpret_cast<lthread *>(th);
	if (t->detached.exchange(true)) return L_EINVAL;
	if (t->finished) { WaitForSingleObject(t->h, INFINITE); CloseHandle(t->h); delete t; }
	return 0;
}
uint64_t p_self() { return uint64_t(self()); }
int p_equal(uint64_t a, uint64_t b) { return a == b; }
// pthread_cancel: deferred, as glibc's is by default: the thread ends at its next cancellation point, here its sleeps,
// select, poll and read (cancel_point). Pinball Brothers' pinprog cancels its io thread, then joins it, whenever it
// opens its boards again.
int p_cancel(uint64_t th)
{
	lthread *t = reinterpret_cast<lthread *>(th);
	if (!t) return 3; // ESRCH
	t->cancel = true;
	return 0;
}
int p_setcancelstate(int state, int *old)
{
	if (state != 0 && state != 1) return L_EINVAL;
	lthread *t = self();
	if (old) *old = t->no_cancel ? 1 : 0;
	t->no_cancel = state == 1;
	return 0;
}
int p_setcanceltype(int, int *old) { if (old) *old = 0; return 0; }
int p_sigmask(int, const void *, void *old) { if (old) memset(old, 0, 128); return 0; }
int p_getschedparam(uint64_t, int *policy, int *param) { *policy = 0; *param = 0; return 0; }
// SCHED_FIFO (1) and SCHED_RR (2) are real time on Linux: a game's board and timing threads ask for them (Pinball
// Brothers' io 30, rtt 20) to run before its others, so they get Windows' highest priorities within the process.
int p_setschedparam(uint64_t th, int policy, const int *param)
{
	lthread *t = reinterpret_cast<lthread *>(th);
	const int p = param ? *param : 0;
	int wp = THREAD_PRIORITY_NORMAL;
	if (policy == 1 || policy == 2)
		wp = p >= 20 ? THREAD_PRIORITY_TIME_CRITICAL : p >= 10 ? THREAD_PRIORITY_HIGHEST : THREAD_PRIORITY_ABOVE_NORMAL;
	if (!SetThreadPriority(t->h, wp)) return errno_from_windows(GetLastError());
	return 0;
}
// the calling thread ends here, as if its start function returned ret
[[noreturn]] void p_exit(void *ret)
{
	lthread *t = self();
	t->result = uint64_t(ret);
	run_key_destructors();
	run_thread_exit_handlers();
	t->finished = true;
	if (!t->ours) log("[elf] pthread_exit on a thread the program did not start");
	if (t->detached) { CloseHandle(t->h); delete t; }
	ExitThread(0);
}

} // namespace

bool cancel_asked()
{
	const lthread *t = t_self;
	return t && t->cancel && !t->no_cancel && !t->finished;
}
void cancel_point()
{
	if (!cancel_asked()) return;
	lthread *t = t_self;
	t->no_cancel = true; // its destructors' own waits
	log("[elf] pthread_cancel: thread %lu ends", GetCurrentThreadId());
	p_exit(reinterpret_cast<void *>(-1)); // PTHREAD_CANCELED
}

namespace {

void p_testcancel() { cancel_point(); }
int p_setname_np(uint64_t th, const char *name)
{
	lthread *t = reinterpret_cast<lthread *>(th);
	wchar_t w[64];
	MultiByteToWideChar(CP_UTF8, 0, name, -1, w, 64);
	w[63] = 0;
	SetThreadDescription(t->h, w);
	return 0;
}
int p_gettid() { return int(GetCurrentThreadId()); }

int p_once(std::atomic<int> *o, const void *fn)
{
	int v = o->load();
	if (v == 2) return 0;
	int zero = 0;
	if (o->compare_exchange_strong(zero, 1)) {
		call(fn, {});
		o->store(2);
		WakeByAddressAll(o);
		return 0;
	}
	while ((v = o->load()) != 2) WaitOnAddress(o, &v, 4, INFINITE);
	return 0;
}

int p_key_create(uint32_t *key, const void *dtor)
{
	for (int k = 0; k < k_keys; k++) {
		bool f = false;
		if (g_keys[k].used.compare_exchange_strong(f, true)) { g_keys[k].dtor = dtor; *key = uint32_t(k); return 0; }
	}
	return L_EAGAIN;
}
int p_key_delete(uint32_t k) { if (k >= k_keys) return L_EINVAL; g_keys[k].used = false; g_keys[k].dtor = nullptr; return 0; }
void *p_getspecific(uint32_t k) { return k < k_keys ? t_values[k] : nullptr; }
int p_setspecific(uint32_t k, const void *v) { if (k >= k_keys) return L_EINVAL; t_values[k] = const_cast<void *>(v); return 0; }

// ---- mutexes, conditions, read-write locks, semaphores

struct lmutex { int lock; uint32_t count; uint32_t owner; uint32_t nusers; int kind; int pad; SRWLOCK srw; uint64_t rest; };
static_assert(sizeof(lmutex) == 40, "pthread_mutex_t");
struct lcond { CONDITION_VARIABLE cv; int clock; int pad; uint64_t rest[4]; };
static_assert(sizeof(lcond) == 48, "pthread_cond_t");
struct lrw { SRWLOCK srw; uint32_t writer; uint32_t pad; uint64_t rest[5]; };
static_assert(sizeof(lrw) == 56, "pthread_rwlock_t");
struct lsem { SRWLOCK srw; CONDITION_VARIABLE cv; uint32_t count; uint32_t pad; uint64_t rest; };
static_assert(sizeof(lsem) == 32, "sem_t");

int m_attr_init(int *a) { *a = 0; return 0; }
int m_attr_settype(int *a, int k) { if (k < 0 || k > 3) return L_EINVAL; *a = k; return 0; }
int m_attr_destroy(int *) { return 0; }
int m_init(lmutex *m, const int *a) { memset(m, 0, sizeof *m); m->kind = a ? (*a & 3) : 0; return 0; }
int m_destroy(lmutex *) { return 0; }
int m_lock(lmutex *m)
{
	const uint32_t me = GetCurrentThreadId();
	if ((m->kind & 3) == 1 && m->owner == me) { m->count++; return 0; }
	if ((m->kind & 3) == 2 && m->owner == me) return L_EDEADLK;
	AcquireSRWLockExclusive(&m->srw);
	m->owner = me;
	m->count = 0;
	return 0;
}
int m_trylock(lmutex *m)
{
	const uint32_t me = GetCurrentThreadId();
	if ((m->kind & 3) == 1 && m->owner == me) { m->count++; return 0; }
	if (!TryAcquireSRWLockExclusive(&m->srw)) return L_EBUSY;
	m->owner = me;
	m->count = 0;
	return 0;
}
int m_unlock(lmutex *m)
{
	if ((m->kind & 3) == 1 && m->count) { m->count--; return 0; }
	if ((m->kind & 3) == 2 && m->owner != GetCurrentThreadId()) return L_EPERM;
	// one nobody holds: glibc's stays free (Heighway Pinball's pinprog does it once, at its start); a release would
	// leave Windows' lock broken, and every later lock of it waiting for good
	if (!m->owner) return 0;
	m->owner = 0;
	ReleaseSRWLockExclusive(&m->srw);
	return 0;
}

int c_attr_init(int *a) { *a = 0; return 0; }
int c_attr_destroy(int *) { return 0; }
int c_attr_setclock(int *a, int clk) { if (clk != 0 && clk != 1) return L_EINVAL; *a = clk; return 0; }
int c_init(lcond *c, const int *a) { memset(c, 0, sizeof *c); c->clock = a ? *a : 0; return 0; }
int c_destroy(lcond *) { return 0; }
int c_wait_ms(lcond *c, lmutex *m, DWORD ms)
{
	const uint32_t count = m->count;
	m->owner = 0;
	m->count = 0;
	const BOOL ok = SleepConditionVariableSRW(&c->cv, &m->srw, ms, 0);
	m->owner = GetCurrentThreadId();
	m->count = count;
	return ok ? 0 : L_ETIMEDOUT;
}
int c_wait(lcond *c, lmutex *m) { return c_wait_ms(c, m, INFINITE); }
int c_timedwait(lcond *c, lmutex *m, const lts *abs) { return c_wait_ms(c, m, ms_until(abs, c->clock)); }
int c_signal(lcond *c) { WakeConditionVariable(&c->cv); return 0; }
int c_broadcast(lcond *c) { WakeAllConditionVariable(&c->cv); return 0; }

int rw_init(lrw *r, const void *) { memset(r, 0, sizeof *r); return 0; }
int rw_destroy(lrw *) { return 0; }
int rw_rdlock(lrw *r) { AcquireSRWLockShared(&r->srw); return 0; }
int rw_wrlock(lrw *r) { AcquireSRWLockExclusive(&r->srw); r->writer = GetCurrentThreadId(); return 0; }
int rw_tryrdlock(lrw *r) { return TryAcquireSRWLockShared(&r->srw) ? 0 : L_EBUSY; }
int rw_trywrlock(lrw *r) { if (!TryAcquireSRWLockExclusive(&r->srw)) return L_EBUSY; r->writer = GetCurrentThreadId(); return 0; }
int rw_unlock(lrw *r)
{
	if (r->writer == GetCurrentThreadId()) { r->writer = 0; ReleaseSRWLockExclusive(&r->srw); }
	else ReleaseSRWLockShared(&r->srw);
	return 0;
}

int s_init(lsem *s, int, unsigned v) { memset(s, 0, sizeof *s); s->count = v; return 0; }
int s_destroy(lsem *) { return 0; }
int s_wait_ms(lsem *s, DWORD ms)
{
	AcquireSRWLockExclusive(&s->srw);
	// the deadline by the performance counter: GetTickCount64 moves in steps of 15.6 ms (timeBeginPeriod or not), which
	// would end a wait up to that much early or late
	const uint64_t until = now_ns_monotonic() + uint64_t(ms) * 1000000;
	while (!s->count) {
		DWORD left = INFINITE;
		if (ms != INFINITE) {
			const uint64_t now = now_ns_monotonic();
			if (now >= until) { ReleaseSRWLockExclusive(&s->srw); return fail(L_ETIMEDOUT); }
			left = DWORD((until - now + 999999) / 1000000);
		}
		SleepConditionVariableSRW(&s->cv, &s->srw, left, 0);
	}
	s->count--;
	ReleaseSRWLockExclusive(&s->srw);
	return 0;
}
int s_wait(lsem *s) { return s_wait_ms(s, INFINITE); }
int s_timedwait(lsem *s, const lts *abs) { return s_wait_ms(s, ms_until(abs, 0)); }
int s_trywait(lsem *s)
{
	AcquireSRWLockExclusive(&s->srw);
	const bool got = s->count > 0;
	if (got) s->count--;
	ReleaseSRWLockExclusive(&s->srw);
	return got ? 0 : fail(L_EAGAIN);
}
int s_post(lsem *s)
{
	AcquireSRWLockExclusive(&s->srw);
	s->count++;
	ReleaseSRWLockExclusive(&s->srw);
	WakeConditionVariable(&s->cv);
	return 0;
}
int s_getvalue(lsem *s, int *v) { *v = int(s->count); return 0; }

// ---- scheduling, sleeping

int sched_yield_() { SwitchToThread(); return 0; }
int sched_getaffinity_(int, size_t n, uint8_t *mask)
{
	memset(mask, 0, n);
	for (int i = 0; i < cpu_count() && size_t(i / 8) < n; i++) mask[i / 8] |= uint8_t(1 << (i % 8));
	return 0;
}
int sched_cpucount_(size_t n, const uint8_t *mask) { int c = 0; for (size_t i = 0; i < n; i++) c += __popcnt(mask[i]); return c; }
int pthread_getaffinity_(uint64_t, size_t n, uint8_t *mask) { return sched_getaffinity_(0, n, mask) < 0 ? L_EINVAL : 0; }
int setpriority_(int, int, int) { return 0; }

void sleep_ns(int64_t ns)
{
	if (ns <= 0) { SwitchToThread(); return; }
	const int64_t look = k_cancel_look_ms * 1000000, end = int64_t(now_ns_monotonic()) + ns;
	do {
		vpmu_sleep::sleep_ns(std::max<int64_t>(std::min(ns, look), 100));   // a cancellation looked for in between
		cancel_point();
		if (ns <= look) break;
		ns = end - int64_t(now_ns_monotonic());
	} while (ns > 0);
}
int nanosleep_(const lts *req, lts *rem)
{
	if (req->nsec < 0 || req->nsec >= 1000000000) return fail(L_EINVAL);
	sleep_ns(req->sec * 1000000000 + req->nsec);
	if (rem) rem->sec = rem->nsec = 0;
	return 0;
}
// clock_nanosleep returns its error (it does not set errno). TIMER_ABSTIME (1): until clock clk reads req, which is
// how a game's tick keeps time without drifting (Pinball Brothers' rtt: every 4 ms on CLOCK_MONOTONIC).
int clock_nanosleep_(int clk, int flags, const lts *req, lts *rem)
{
	if (req->nsec < 0 || req->nsec >= 1000000000) return L_EINVAL;
	int64_t ns = req->sec * 1000000000 + req->nsec;
	if (flags & 1) ns -= clk == 0 ? realtime_ns_now() : int64_t(now_ns_monotonic());
	else if (rem) rem->sec = rem->nsec = 0;
	if (ns > 0) sleep_ns(ns);
	return 0;
}
int usleep_(uint32_t us) { sleep_ns(int64_t(us) * 1000); return 0; }
unsigned sleep_(unsigned s) { sleep_ns(int64_t(s) * 1000000000); return 0; }
int pause_() { for (;;) sleep_ns(1000000000); }   // until a signal: none comes here

// ---- syscall: the few the libraries make directly

int64_t futex(int *addr, int op, int val, const lts *t, int *, int)
{
	const int cmd = op & 0x7f;
	if (cmd == 0 || cmd == 9) { // FUTEX_WAIT, FUTEX_WAIT_BITSET
		if (*reinterpret_cast<volatile int *>(addr) != val) return fail(L_EAGAIN);
		DWORD ms = INFINITE;
		if (t) {
			if (cmd == 0) {
				const int64_t ns = t->sec * 1000000000 + t->nsec;
				ms = DWORD(std::min<int64_t>((ns + 999999) / 1000000, 0x7ffffff0));
			} else {
				ms = ms_until(t, (op & 256) ? 0 : 1);
			}
		}
		if (!WaitOnAddress(addr, &val, 4, ms) && GetLastError() == ERROR_TIMEOUT) return fail(L_ETIMEDOUT);
		return 0;
	}
	if (cmd == 1 || cmd == 10) { // FUTEX_WAKE, FUTEX_WAKE_BITSET
		if (val >= 0x7fffffff || val > 64) WakeByAddressAll(addr);
		else for (int i = 0; i < val; i++) WakeByAddressSingle(addr);
		return 0;
	}
	log("[elf] futex op %d: not done", op);
	return fail(L_ENOSYS);
}

int64_t syscall_(int64_t n, sysv_va *va)
{
	switch (n) {
	case 186: return int64_t(GetCurrentThreadId()); // gettid
	case 202: { // futex
		int *addr = reinterpret_cast<int *>(va_u64(va));
		const int op = int(va_u64(va)), val = int(va_u64(va));
		const lts *t = reinterpret_cast<const lts *>(va_u64(va));
		int *a2 = reinterpret_cast<int *>(va_u64(va));
		const int v3 = int(va_u64(va));
		return futex(addr, op, val, t, a2, v3);
	}
	case 318: { // getrandom
		void *buf = reinterpret_cast<void *>(va_u64(va));
		const size_t len = size_t(va_u64(va));
		BCryptGenRandom(nullptr, static_cast<PUCHAR>(buf), ULONG(len), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
		return int64_t(len);
	}
	case 324: return 0; // membarrier
	}
	log("[elf] syscall %lld: not done", (long long)n);
	return fail(L_ENOSYS);
}

// ---- signals: kept; nothing raises them but raise()

struct lsigaction { const void *handler; uint64_t mask[16]; int flags; int pad; const void *restorer; };
const void *g_handlers[65];

const void *signal_(int sig, const void *h)
{
	if (sig < 1 || sig > 64) { linux_errno() = L_EINVAL; return reinterpret_cast<const void *>(-1); }
	const void *old = g_handlers[sig];
	g_handlers[sig] = h;
	return old;
}
int sigaction_(int sig, const lsigaction *act, lsigaction *old)
{
	if (sig < 1 || sig > 64) return fail(L_EINVAL);
	if (old) { memset(old, 0, sizeof *old); old->handler = g_handlers[sig]; }
	if (act) g_handlers[sig] = act->handler;
	return 0;
}
int sigemptyset_(uint64_t *set) { memset(set, 0, 128); return 0; }
int sigfillset_(uint64_t *set) { memset(set, 0xff, 128); return 0; }
int sigdelset_(uint64_t *set, int sig) { if (sig < 1 || sig > 64) return fail(L_EINVAL); set[0] &= ~(1ull << (sig - 1)); return 0; }
int sigismember_(const uint64_t *set, int sig) { if (sig < 1 || sig > 64) return fail(L_EINVAL); return int((set[0] >> (sig - 1)) & 1); }
int sigaddset_(uint64_t *set, int sig) { if (sig < 1 || sig > 64) return fail(L_EINVAL); set[0] |= 1ull << (sig - 1); return 0; }
int sigprocmask_(int, const void *, void *old) { if (old) memset(old, 0, 128); return 0; }
int raise_(int sig)
{
	const void *h = sig >= 1 && sig <= 64 ? g_handlers[sig] : nullptr;
	if (h && h != reinterpret_cast<const void *>(1)) { call(h, { uint64_t(sig) }); return 0; }
	if (h == reinterpret_cast<const void *>(1)) return 0; // SIG_IGN
	if (sig == 6 || sig == 11 || sig == 15 || sig == 2 || sig == 9) fatal("[elf] the program raised signal %d", sig);
	return 0;
}
int kill_(int pid, int sig)
{
	if (pid == int(GetCurrentProcessId()) || pid == 0) return sig ? raise_(sig) : 0;
	log("[elf] kill(%d, %d): no such process", pid, sig);
	return fail(L_ESRCH);
}
int sigrtmin_() { return 34; }
int sigrtmax_() { return 64; }

// ---- what the host does not do

int not_done_(const char *what) { log("[elf] %s: not done", what); return fail(L_ENOSYS); }
#define NOT_DONE(n) int64_t n##_() { return not_done_(#n); }
NOT_DONE(fork) NOT_DONE(vfork) NOT_DONE(execvp) NOT_DONE(execlp) NOT_DONE(waitpid) NOT_DONE(getcontext)
NOT_DONE(makecontext) NOT_DONE(setcontext) NOT_DONE(shmget) NOT_DONE(shmctl) NOT_DONE(eventfd)
NOT_DONE(timerfd_create) NOT_DONE(timerfd_settime) NOT_DONE(inotify_init1) NOT_DONE(inotify_add_watch)
NOT_DONE(name_to_handle_at)
void *shmat_() { not_done_("shmat"); return reinterpret_cast<void *>(-1); }
int shmdt_() { return not_done_("shmdt"); }

} // namespace

void register_thread()
{
#define S(n, f, sig) { n, reinterpret_cast<void *>(&f), sig }
	static const fn_entry fns[] = {
		S("pthread_attr_init", p_attr_init, "i:p"),
		S("pthread_attr_destroy", p_attr_destroy, "i:p"),
		S("pthread_attr_setdetachstate", p_attr_setdetachstate, "i:pi"),
		S("pthread_attr_getdetachstate", p_attr_getdetachstate, "i:pp"),
		S("pthread_attr_setstacksize", p_attr_setstacksize, "i:pi"),
		S("pthread_attr_setschedpolicy", p_attr_ok, "i:pi"),
		S("pthread_attr_setscope", p_attr_ok, "i:pi"),
		S("pthread_create", p_create, "i:pppp"),
		S("pthread_join", p_join, "i:ip"),
		S("pthread_detach", p_detach, "i:i"),
		S("pthread_self", p_self, "i:"),
		S("pthread_equal", p_equal, "i:ii"),
		S("pthread_cancel", p_cancel, "i:i"),
		S("pthread_testcancel", p_testcancel, "v:"),
		S("pthread_setcancelstate", p_setcancelstate, "i:ip"),
		S("pthread_setcanceltype", p_setcanceltype, "i:ip"),
		S("pthread_sigmask", p_sigmask, "i:ipp"),
		S("pthread_getschedparam", p_getschedparam, "i:ipp"),
		S("pthread_setname_np", p_setname_np, "i:ip"),
		S("pthread_setschedparam", p_setschedparam, "i:iip"),
		S("pthread_exit", p_exit, "v:p"),
		S("gettid", p_gettid, "i:"),
		S("pthread_once", p_once, "i:pp"),
		S("pthread_key_create", p_key_create, "i:pp"),
		S("__pthread_key_create", p_key_create, "i:pp"),
		S("pthread_key_delete", p_key_delete, "i:i"),
		S("pthread_getspecific", p_getspecific, "p:i"),
		S("pthread_setspecific", p_setspecific, "i:ip"),
		S("pthread_mutexattr_init", m_attr_init, "i:p"),
		S("pthread_mutexattr_settype", m_attr_settype, "i:pi"),
		S("pthread_mutexattr_destroy", m_attr_destroy, "i:p"),
		S("pthread_mutex_init", m_init, "i:pp"),
		S("pthread_mutex_destroy", m_destroy, "i:p"),
		S("pthread_mutex_lock", m_lock, "i:p"),
		S("pthread_mutex_trylock", m_trylock, "i:p"),
		S("pthread_mutex_unlock", m_unlock, "i:p"),
		S("pthread_condattr_init", c_attr_init, "i:p"),
		S("pthread_condattr_destroy", c_attr_destroy, "i:p"),
		S("pthread_condattr_setclock", c_attr_setclock, "i:pi"),
		S("pthread_cond_init", c_init, "i:pp"),
		S("pthread_cond_destroy", c_destroy, "i:p"),
		S("pthread_cond_wait", c_wait, "i:pp"),
		S("pthread_cond_timedwait", c_timedwait, "i:ppp"),
		S("pthread_cond_signal", c_signal, "i:p"),
		S("pthread_cond_broadcast", c_broadcast, "i:p"),
		S("pthread_rwlock_init", rw_init, "i:pp"),
		S("pthread_rwlock_destroy", rw_destroy, "i:p"),
		S("pthread_rwlock_rdlock", rw_rdlock, "i:p"),
		S("pthread_rwlock_wrlock", rw_wrlock, "i:p"),
		S("pthread_rwlock_tryrdlock", rw_tryrdlock, "i:p"),
		S("pthread_rwlock_trywrlock", rw_trywrlock, "i:p"),
		S("pthread_rwlock_unlock", rw_unlock, "i:p"),
		S("sem_init", s_init, "i:pii"),
		S("sem_destroy", s_destroy, "i:p"),
		S("sem_wait", s_wait, "i:p"),
		S("sem_timedwait", s_timedwait, "i:pp"),
		S("sem_trywait", s_trywait, "i:p"),
		S("sem_post", s_post, "i:p"),
		S("sem_getvalue", s_getvalue, "i:pp"),
		S("sched_yield", sched_yield_, "i:"),
		S("sched_getaffinity", sched_getaffinity_, "i:iip"),
		S("pthread_getaffinity_np", pthread_getaffinity_, "i:iip"),
		S("__sched_cpucount", sched_cpucount_, "i:ip"),
		S("setpriority", setpriority_, "i:iii"),
		S("nanosleep", nanosleep_, "i:pp"),
		S("clock_nanosleep", clock_nanosleep_, "i:iipp"),
		S("usleep", usleep_, "i:i"),
		S("sleep", sleep_, "i:i"),
		S("pause", pause_, "i:"),
		S("syscall", syscall_, "i:i."),
		S("signal", signal_, "p:ip"),
		S("sigaction", sigaction_, "i:ipp"),
		S("sigemptyset", sigemptyset_, "i:p"),
		S("sigaddset", sigaddset_, "i:pi"),
		S("sigfillset", sigfillset_, "i:p"),
		S("sigdelset", sigdelset_, "i:pi"),
		S("sigismember", sigismember_, "i:pi"),
		S("sigprocmask", sigprocmask_, "i:ipp"),
		S("raise", raise_, "i:i"),
		S("kill", kill_, "i:ii"),
		S("__libc_current_sigrtmin", sigrtmin_, "i:"),
		S("__libc_current_sigrtmax", sigrtmax_, "i:"),
		S("fork", fork_, "i:"),
		S("vfork", vfork_, "i:"),
		S("execvp", execvp_, "i:"),
		S("execlp", execlp_, "i:"),
		S("waitpid", waitpid_, "i:"),
		S("getcontext", getcontext_, "i:"),
		S("makecontext", makecontext_, "i:"),
		S("setcontext", setcontext_, "i:"),
		S("shmget", shmget_, "i:"),
		S("shmctl", shmctl_, "i:"),
		S("shmat", shmat_, "p:"),
		S("shmdt", shmdt_, "i:"),
		S("eventfd", eventfd_, "i:"),
		S("timerfd_create", timerfd_create_, "i:"),
		S("timerfd_settime", timerfd_settime_, "i:"),
		S("inotify_init1", inotify_init1_, "i:"),
		S("inotify_add_watch", inotify_add_watch_, "i:"),
		S("name_to_handle_at", name_to_handle_at_, "i:"),
	};
#undef S
	provide("libc.so.6", fns, sizeof fns / sizeof fns[0]);
}

} // namespace elf_host
