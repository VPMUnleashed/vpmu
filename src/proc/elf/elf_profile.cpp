// license:BSD-3-Clause

// VPMU's ELF host - where the program's time goes (VPMU_ELF_PROFILE=1; off otherwise). A thread of ours looks at
// each of the process's threads every millisecond: one that ran since the last look (its cycle count moved) counts
// its instruction pointer, weighed by the cycles it used since (a thread that woke for a moment weighs little), taken while it is suspended for that moment (nothing is allocated meanwhile: it may hold
// the heap's lock). Every 10 s the log gets the top places: an ELF library's function (the nearest symbol it
// exports: a stripped library's own functions show as the export before them) or a Windows module (ours:
// elf_host.exe; the system's DLLs), with each one's share of the samples, and how many threads ran. A sample in
// a Windows module also names the ELF code that called in: the first address in the thread's stack (16 KB of it,
// copied while it is suspended) that is in an ELF library, most likely the return from its call to us.

#include "elf_host.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace elf_host {

namespace {

struct watched { DWORD id; HANDLE h; ULONG64 cycles; };

std::string place_of(uint64_t pc)
{
	if (module *m = module_at(reinterpret_cast<void *>(pc))) {
		void *at = nullptr;
		const char *s = nearest_symbol(m, reinterpret_cast<void *>(pc), &at);
		char b[512];
		snprintf(b, sizeof b, "%s!%s", module_name(m), s ? s : "?");
		return b;
	}
	HMODULE h = nullptr;
	if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			reinterpret_cast<LPCWSTR>(pc), &h)) {
		wchar_t w[MAX_PATH];
		const DWORD n = GetModuleFileNameW(h, w, MAX_PATH);
		std::string s;
		for (DWORD i = 0; i < n; i++) s += char(w[i] < 128 ? w[i] : '?');
		const size_t slash = s.find_last_of("\\/");
		if (slash != std::string::npos) s = s.substr(slash + 1);
		// the export before it (ntdll's functions are all exported: RtlAllocateHeap, NtWaitForAlertByThreadId...)
		const uint8_t *base = reinterpret_cast<const uint8_t *>(h);
		const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
		const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
		const IMAGE_DATA_DIRECTORY &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
		if (dir.VirtualAddress && dir.Size) {
			const auto *ex = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY *>(base + dir.VirtualAddress);
			const DWORD *fns = reinterpret_cast<const DWORD *>(base + ex->AddressOfFunctions);
			const DWORD *names = reinterpret_cast<const DWORD *>(base + ex->AddressOfNames);
			const WORD *ords = reinterpret_cast<const WORD *>(base + ex->AddressOfNameOrdinals);
			const DWORD rva = DWORD(pc - uint64_t(base));
			DWORD best = 0;
			const char *best_name = nullptr;
			for (DWORD i = 0; i < ex->NumberOfNames; i++) {
				const DWORD f = fns[ords[i]];
				if (f <= rva && f > best && !(f >= dir.VirtualAddress && f < dir.VirtualAddress + dir.Size)) {
					best = f;
					best_name = reinterpret_cast<const char *>(base + names[i]);
				}
			}
			if (best_name) s += std::string("!") + best_name;
		}
		return s;
	}
	return "(no module: generated code)";   // the thunks between the program and us
}

void run()
{
	const DWORD self = GetCurrentThreadId(), pid = GetCurrentProcessId();
	std::vector<watched> threads;
	std::unordered_map<uint64_t, uint64_t> hits;
	std::unordered_map<uint64_t, uint64_t> callers;   // a Windows module's sample: (pc's place key, the ELF caller)
	std::vector<uint64_t> stack(2048);
	uint64_t samples = 0, looks = 0, running_sum = 0, weight = 0;
	ULONGLONG listed = 0, reported = GetTickCount64();
	for (;;) {
		const ULONGLONG now = GetTickCount64();
		if (now - listed >= 500) {
			listed = now;
			HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
			THREADENTRY32 te { sizeof te };
			std::vector<watched> fresh;
			for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
				if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) continue;
				auto it = std::find_if(threads.begin(), threads.end(), [&](const watched &w) { return w.id == te.th32ThreadID; });
				if (it != threads.end()) { fresh.push_back(*it); it->h = nullptr; continue; }
				HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
				if (h) { ULONG64 c = 0; QueryThreadCycleTime(h, &c); fresh.push_back({ te.th32ThreadID, h, c }); }
			}
			CloseHandle(snap);
			for (auto &w : threads) if (w.h) CloseHandle(w.h);
			threads.swap(fresh);
		}
		uint64_t ran = 0;
		for (auto &w : threads) {
			ULONG64 c = 0;
			if (!QueryThreadCycleTime(w.h, &c) || c == w.cycles) continue;
			const uint64_t used = c - w.cycles;
			w.cycles = c;
			if (SuspendThread(w.h) == DWORD(-1)) continue;
			CONTEXT ctx {};
			ctx.ContextFlags = CONTEXT_CONTROL;
			const bool got = GetThreadContext(w.h, &ctx) != 0;
			SIZE_T copied = 0;
			if (got && !module_at(reinterpret_cast<void *>(ctx.Rip)))
				ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(ctx.Rsp), stack.data(), stack.size() * 8, &copied);
			ResumeThread(w.h);
			if (!got) continue;
			hits[ctx.Rip] += used;
			weight += used;
			if (copied) {
				uint64_t caller = 0;
				for (size_t i = 0; i < copied / 8 && !caller; i++)
					if (module_at(reinterpret_cast<void *>(stack[i]))) caller = stack[i];
				callers[caller] += used;
			}
			samples++;
			ran++;
		}
		looks++;
		running_sum += ran;
		if (now - reported >= 10000 && samples) {
			std::map<std::string, uint64_t> by;
			for (auto &[pc, n] : hits) by[place_of(pc)] += n;
			std::vector<std::pair<uint64_t, std::string>> top;
			for (auto &[p, n] : by) top.push_back({ n, p });
			std::sort(top.rbegin(), top.rend());
			log("[profile] %llu samples over %.1f s, %.2f threads ran each millisecond, %.2f G cycles (shares of them):",
				(unsigned long long)samples, (now - reported) / 1000.0, looks ? double(running_sum) / double(looks) : 0.0, double(weight) / 1e9);
			for (size_t i = 0; i < top.size() && i < 25; i++)
				log("[profile] %5.1f%% %s", 100.0 * double(top[i].first) / double(weight), top[i].second.c_str());
			// the hottest addresses, by their module's offset (for a stripped library: find the function by it)
			std::vector<std::pair<uint64_t, uint64_t>> hot;
			for (auto &[pc, n] : hits) hot.push_back({ n, pc });
			std::sort(hot.rbegin(), hot.rend());
			for (size_t i = 0; i < hot.size() && i < 12; i++) {
				module *m = module_at(reinterpret_cast<void *>(hot[i].second));
				if (!m) continue;
				log("[profile] %5.1f%% at %s+0x%llx", 100.0 * double(hot[i].first) / double(weight), module_name(m),
					(unsigned long long)(hot[i].second - module_base(m)));
			}
			std::map<std::string, uint64_t> cby;
			for (auto &[pc, n] : callers) cby[pc ? place_of(pc) : std::string("(no ELF caller in reach)")] += n;
			std::vector<std::pair<uint64_t, std::string>> ctop;
			for (auto &[p, n] : cby) ctop.push_back({ n, p });
			std::sort(ctop.rbegin(), ctop.rend());
			for (size_t i = 0; i < ctop.size() && i < 15; i++)
				log("[profile] %5.1f%% in Windows, called from %s", 100.0 * double(ctop[i].first) / double(weight), ctop[i].second.c_str());
			hits.clear();
			callers.clear();
			samples = looks = running_sum = weight = 0;
			reported = now;
		}
		Sleep(1);
	}
}

// VPMU_ELF_STACKS=<ms>[,<ms>...]: at each of those times from the start, every thread's place and the ELF code its
// stack holds (the addresses in its 16 KB that are in an ELF library: most of them returns), for a program that waits
// where it should not
void stacks(std::vector<int> at)
{
	const ULONGLONG t0 = GetTickCount64();
	const DWORD self = GetCurrentThreadId(), pid = GetCurrentProcessId();
	std::vector<uint64_t> stack(2048);
	for (int ms : at) {
		while (GetTickCount64() - t0 < ULONGLONG(ms)) Sleep(5);
		log("[stacks] at %d ms:", ms);
		HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
		THREADENTRY32 te { sizeof te };
		for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
			if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) continue;
			HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, te.th32ThreadID);
			if (!h) continue;
			if (SuspendThread(h) == DWORD(-1)) { CloseHandle(h); continue; }
			CONTEXT ctx {};
			ctx.ContextFlags = CONTEXT_CONTROL;
			SIZE_T copied = 0;
			const bool got = GetThreadContext(h, &ctx) != 0;
			if (got) ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(ctx.Rsp), stack.data(), stack.size() * 8, &copied);
			ResumeThread(h);
			CloseHandle(h);
			if (!got) continue;
			std::string chain;
			int n = 0;
			for (size_t i = 0; i < copied / 8 && n < 14; i++) {
				module *m = module_at(reinterpret_cast<void *>(stack[i]));
				if (!m) continue;
				char b[96];
				snprintf(b, sizeof b, " <- %s+0x%llx", module_name(m), (unsigned long long)(stack[i] - module_base(m)));
				chain += b;
				n++;
			}
			log("[stacks] thread %lu at %s%s", te.th32ThreadID, place_of(ctx.Rip).c_str(), chain.c_str());
		}
		CloseHandle(snap);
	}
}

} // namespace

void start_profile()
{
	if (const char *st = getenv("VPMU_ELF_STACKS"); st && *st) {
		std::vector<int> at;
		for (const char *p = st; *p;) { at.push_back(atoi(p)); while (*p && *p != ',') p++; if (*p) p++; }
		std::sort(at.begin(), at.end());
		std::thread(stacks, at).detach();
	}
	const char *v = getenv("VPMU_ELF_PROFILE");
	if (!v || strcmp(v, "1")) return;
	log("[profile] on: each running thread's place, every millisecond, the top every 10 s");
	std::thread(run).detach();
}

} // namespace elf_host
