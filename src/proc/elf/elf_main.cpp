// license:BSD-3-Clause

// VPMU's ELF host - the program: runs a game's Linux program from its files.
//
//   elf_host.exe --root <folder> [--upper <folder>] [--map /linux/path=<folder>]... [--cwd /opt]
//                [--env NAME=VALUE]... [--log <file>] -- /game/alien/pinprog [arguments...]
//
// --root is the game's tree (its root filesystem, never written); --upper takes the program's writes; a --map gives
// a Linux folder a host folder of its own (the game's settings). The program runs on a thread of its own with a
// Linux-sized stack; a crash in it is logged with the library, the offset and the nearest symbol.

#include "elf_host.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <timeapi.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" void elf_fpu_init();

namespace {

struct options {
	std::string program;
	std::vector<std::string> args;
	std::string cwd = "/opt";
	int result = 126;
};
options g_opt;

void describe(const char *what, const void *addr)
{
	using namespace elf_host;
	module *m = module_at(addr);
	if (!m) { log("  %s %p", what, addr); return; }
	void *sa = nullptr;
	const char *sym = nearest_symbol(m, addr, &sa);
	log("  %s %p = %s+0x%llx (%s+0x%llx)", what, addr, module_name(m), (unsigned long long)(uintptr_t(addr) - module_base(m)),
		sym ? sym : "?", (unsigned long long)(uintptr_t(addr) - uintptr_t(sa)));
}

LONG CALLBACK crashed(EXCEPTION_POINTERS *ep)
{
	const DWORD code = ep->ExceptionRecord->ExceptionCode;
	switch (code) {
	case EXCEPTION_ACCESS_VIOLATION: case EXCEPTION_ILLEGAL_INSTRUCTION: case EXCEPTION_PRIV_INSTRUCTION:
	case EXCEPTION_INT_DIVIDE_BY_ZERO: case EXCEPTION_STACK_OVERFLOW: case EXCEPTION_IN_PAGE_ERROR:
	case EXCEPTION_DATATYPE_MISALIGNMENT: case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: case EXCEPTION_BREAKPOINT:
		break;
	default:
		return EXCEPTION_CONTINUE_SEARCH;
	}
	using namespace elf_host;
	if (code == EXCEPTION_ACCESS_VIOLATION && picture_fault(reinterpret_cast<void *>(ep->ExceptionRecord->ExceptionInformation[1])))
		return EXCEPTION_CONTINUE_EXECUTION;
	const CONTEXT *c = ep->ContextRecord;
	log("[elf] crash: exception 0x%08lx", code);
	describe("at", reinterpret_cast<void *>(c->Rip));
	if (code == EXCEPTION_ACCESS_VIOLATION)
		log("  %s address %p", ep->ExceptionRecord->ExceptionInformation[0] == 1 ? "writing" : ep->ExceptionRecord->ExceptionInformation[0] == 8 ? "running" : "reading",
			reinterpret_cast<void *>(ep->ExceptionRecord->ExceptionInformation[1]));
	log("  rax %016llx rbx %016llx rcx %016llx rdx %016llx", c->Rax, c->Rbx, c->Rcx, c->Rdx);
	log("  rsi %016llx rdi %016llx rbp %016llx rsp %016llx", c->Rsi, c->Rdi, c->Rbp, c->Rsp);
	log("  r8  %016llx r9  %016llx r10 %016llx r11 %016llx", c->R8, c->R9, c->R10, c->R11);
	log("  r12 %016llx r13 %016llx r14 %016llx r15 %016llx", c->R12, c->R13, c->R14, c->R15);
	// return addresses on the stack, in the program's libraries
	const uint64_t *sp = reinterpret_cast<const uint64_t *>(c->Rsp);
	int shown = 0;
	for (int i = 0; i < 4096 && shown < 90; i++) {
		MEMORY_BASIC_INFORMATION mbi;
		if (!VirtualQuery(sp + i, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) break;
		const void *v = reinterpret_cast<const void *>(sp[i]);
		if (module_at(v)) { char what[32]; snprintf(what, sizeof what, "stack+%x", i * 8); describe(what, v); shown++; }
	}
	flush_all_files();
	TerminateProcess(GetCurrentProcess(), 139);
	return EXCEPTION_CONTINUE_SEARCH;
}

void __cdecl no_abort(const wchar_t *, const wchar_t *, const wchar_t *, unsigned, uintptr_t) {}

DWORD WINAPI program_thread(void *)
{
	elf_fpu_init();
	std::string err;
	elf_host::cwd() = g_opt.cwd;
	elf_host::run_program(g_opt.program, g_opt.args, err);
	elf_host::log("[elf] %s did not start: %s", g_opt.program.c_str(), err.c_str());
	return 126;
}

int usage()
{
	fprintf(stderr, "elf_host --root <folder> [--upper <folder>] [--map /path=<folder>]... [--cwd /opt] [--env N=V]... [--log <file>] -- <program> [args]\n");
	return 2;
}

} // namespace

int main(int argc, char **argv)
{
	using namespace elf_host;
	std::string root, upper, logfile;
	std::vector<std::pair<std::string, std::string>> maps, env;
	int i = 1;
	for (; i < argc; i++) {
		const std::string a = argv[i];
		auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
		if (a == "--") { i++; break; }
		if (a == "--root") root = next();
		else if (a == "--upper") upper = next();
		else if (a == "--cwd") g_opt.cwd = next();
		else if (a == "--log") logfile = next();
		else if (a == "--map" || a == "--env") {
			const std::string v = next();
			const size_t eq = v.find('=');
			if (eq == std::string::npos) return usage();
			(a == "--map" ? maps : env).push_back({ v.substr(0, eq), v.substr(eq + 1) });
		} else return usage();
	}
	if (root.empty() || i >= argc) return usage();
	g_opt.program = argv[i];
	for (; i < argc; i++) g_opt.args.push_back(argv[i]);
	if (!logfile.empty()) _putenv_s("VPMU_ELF_LOG", logfile.c_str());

	_set_invalid_parameter_handler(no_abort);
	_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
	SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
	AddVectoredExceptionHandler(1, crashed);
	timeBeginPeriod(1);

	for (auto &c : root) if (c == '\\') c = '/';
	if (std::string why; !set_root(root, why)) {
		log("[elf] the game's files: %s", why.c_str());
		fprintf(stderr, "elf_host: %s\n", why.c_str());
		return 3;
	}
	if (!upper.empty()) set_upper(upper);
	set_program_path(g_opt.program);
	for (auto &[l, h] : maps) add_map(l, h);
	// the machine's environment (its init and run.sh), then the caller's
	for (auto &[k, v] : std::vector<std::pair<std::string, std::string>>{ { "HOME", "/root" }, { "USER", "root" },
			{ "LOGNAME", "root" }, { "PATH", "/bin:/sbin:/usr/bin:/usr/sbin" }, { "SHELL", "/bin/sh" }, { "TERM", "linux" },
			{ "DISPLAY", ":0" }, { "PWD", g_opt.cwd } })
		set_program_env(k, v);
	for (auto &[k, v] : env) set_program_env(k, v);
	const std::string base = g_opt.program.substr(g_opt.program.rfind('/') + 1);
	set_progname(base.c_str());
	register_libc();
	if (!register_av()) register_sdl();
	start_profile();
	if (const char *dir = getenv("VPMU_ELF_READ_AHEAD"); dir && *dir) read_ahead(dir);
	log("[elf] %s, root %s%s%s", g_opt.program.c_str(), root.c_str(), upper.empty() ? "" : ", writes to ", upper.c_str());

	// a Linux main thread's stack: 16 MB, all of it committed
	HANDLE t = CreateThread(nullptr, size_t(16) << 20, program_thread, nullptr, 0, nullptr);
	if (!t) { log("[elf] no thread for the program"); return 126; }
	WaitForSingleObject(t, INFINITE);
	DWORD code = 126;
	GetExitCodeThread(t, &code);
	flush_all_files();
	return int(code);
}

#pragma comment(lib, "winmm.lib")
