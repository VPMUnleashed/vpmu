// license:BSD-3-Clause
//
// VPMU's sleep for pacing, to about half a millisecond. On Windows a plain Sleep (and so std::this_thread::sleep_for)
// lasts at least a tick of the program's timer resolution: 15.6 ms unless it called timeBeginPeriod (each program has its
// own since Windows 10 2004). A high-resolution waitable timer (Windows 10 1803 and later) does not go by that; before
// 1803 an ordinary one, which does. One timer a thread, made at its first sleep. Elsewhere sleep_for, which is precise
// there. Header only.

#ifndef VPMU_COMMON_SLEEP_H
#define VPMU_COMMON_SLEEP_H

#include <cstdint>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <chrono>
#include <thread>
#endif

namespace vpmu_sleep {

#ifdef _WIN32
namespace detail {
// the thread's timer, closed with the thread; fine: a high-resolution one
struct timer {
	HANDLE h;
	bool fine;
	timer()
	{
		h = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
		fine = h != nullptr;
		if (!h) h = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
	}
	~timer()
	{
		if (h) CloseHandle(h);
	}
	timer(const timer &) = delete;
	timer &operator=(const timer &) = delete;
};
inline timer &mine()
{
	thread_local timer t;
	return t;
}
} // namespace detail
#endif

// true when a sleep is that precise: false on Windows before 10 1803, where it goes by the program's timer resolution
// (a caller that must not wait longer may spin instead)
inline bool precise()
{
#ifdef _WIN32
	return detail::mine().fine;
#else
	return true;
#endif
}

// ns nanoseconds, give or take half a millisecond on Windows (nothing at all: <= 0)
inline void sleep_ns(int64_t ns)
{
	if (ns <= 0) return;
#ifdef _WIN32
	detail::timer &t = detail::mine();
	LARGE_INTEGER due;
	due.QuadPart = -(ns + 99) / 100;   // relative, in 100 ns
	if (t.h && SetWaitableTimer(t.h, &due, 0, nullptr, nullptr, FALSE)) {
		WaitForSingleObject(t.h, INFINITE);
		return;
	}
	Sleep(DWORD((ns + 999999) / 1000000));   // no timer at all: the program's resolution
#else
	std::this_thread::sleep_for(std::chrono::nanoseconds(ns));
#endif
}

inline void sleep_us(int64_t us) { sleep_ns(us * 1000); }
inline void sleep_s(double s) { sleep_ns(int64_t(s * 1e9)); }

} // namespace vpmu_sleep

#endif
