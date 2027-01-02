// license:BSD-3-Clause

// VPMU's ELF host: runs a game's own Linux x86-64 programs (the maker's, from its set) on Windows, natively.
//
// The host maps the program and the libraries it needs (the image's own: the C++ library, boost, ffmpeg, SDL2...)
// as Linux would, and stands in for the few that touch the machine: the C library (libc, libm, libpthread, libdl,
// ld-linux: ours, over Windows) and the USB chip's library (libftdi1: VPMU's board link); SDL2's windows are ours
// (elf_sdl.cpp) and so is the sound device its OSS driver writes to (/dev/dsp: elf_dsp.cpp). The program's code
// runs as it is, but for one patch: its stack guard reads fs:[0x28], which Windows does not let a program point
// anywhere, so each such read is made a constant.
//
// Calls cross between two conventions: the program's (System V AMD64) and Windows x64. Each function of ours the
// program calls goes through a thunk made from its signature (elf_thunk.cpp); each call of ours into the program's
// code (main, its threads, callbacks) goes through elf_call (elf_abi.asm).

#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

namespace elf_host {

// ---- the two conventions

// A System V va_list as a variadic call of the program's hands it over (the AMD64 ABI's layout).
struct sysv_va {
	uint32_t gp_offset, fp_offset;
	uint8_t *overflow;
	uint8_t *reg_save;
};
uint64_t va_u64(sysv_va *v);
double va_f64(sysv_va *v);
double va_f80(sysv_va *v); // a long double (80 bits, in memory), as a double

// A function of ours for the program: a System V thunk for impl, a Windows x64 function. sig = "R:ARGS", R and
// each argument one of i (an integer or a pointer), d (double), f (float), L (long double: a double for impl);
// R also v (void). ARGS may end in '.': variadic, impl takes a sysv_va * after the fixed arguments.
void *thunk(void *impl, const char *sig, const char *traced_name = nullptr); // traced_name: VPMU_ELF_TRACE_CALLS
void zero_stack_below();            // before the program runs on this thread: the zeroed stack Linux would give it
void trace_this_thread(bool on);    // VPMU_ELF_TRACE_CALLS=1: log this thread's calls into ours
// The program's function fn, from our code: integer arguments (at most 16) and up to 8 doubles.
uint64_t call(const void *fn, std::initializer_list<uint64_t> args);
uint64_t call_v(const void *fn, const uint64_t *args, size_t n, const double *fargs = nullptr, size_t nf = 0);

// ---- what the host gives in place of a library

struct fn_entry {
	const char *name;
	void *impl;
	const char *sig; // nullptr: impl is a System V function already (elf_abi.asm)
};
struct data_entry {
	const char *name;
	void *addr;
	size_t size;
};
void provide(const char *soname, const fn_entry *fns, size_t n);
void provide_data(const char *soname, const data_entry *d, size_t n);
// the same, for a program that needs the library `needed` only (else none of them are ours)
void provide_for(const char *soname, const char *needed, const fn_entry *fns, size_t n);
// the libraries of ours (each elf_libc_*.cpp registers its part)
void register_libc();

// ---- the loaded programs (elf_loader.cpp)

struct module;
// loads a library by its soname (or a path in the image) with what it needs, running its initialisers; nullptr
// and error when it cannot
module *load_library(const std::string &name, std::string &error);
void *find_symbol(module *in, const char *name); // in: nullptr = every module, in load order
// a variable of ours the program copied into itself (a COPY relocation): its copy, which is the variable from then
// on (glibc points even libc at it); nullptr when it was not copied. find_symbol finds ours first.
void *copied_data(const char *name);
module *module_at(const void *addr);
const char *module_name(module *m);
bool module_span(module *m, uint8_t **mem, size_t *span); // an ELF file's memory, as mapped
uintptr_t module_base(module *m);
// _dl_find_object and dl_iterate_phdr's information
bool module_eh(const void *pc, void **map_start, void **map_end, void **eh_frame, void **link_map);
int each_module(const void *callback, void *data); // dl_iterate_phdr
void *tls_get(uint64_t module_id, uint64_t offset);
void thread_starts();   // a thread that will run the program's code: its own thread-local storage, as fs would point at
bool image_has(const std::string &soname);   // the image has this library
// the program and its arguments: maps and starts it on the calling thread; returns only when it fails to start
int run_program(const std::string &path, const std::vector<std::string> &args, std::string &error);
[[noreturn]] void exit_program(int status); // atexit handlers, then the process ends
void at_exit(const void *fn, void *arg, void *dso);

// ---- the image's files (elf_files.cpp)

// the host path for a path of the program's, after its own working directory and the maps; empty: none
std::string host_path(const std::string &linux_path);
// the game's files, read only: a folder, or a folder in the set's zip (<set>.zip/game/root); false with why
bool set_root(const std::string &host_dir, std::string &error);
bool host_file(const std::string &host);                              // a host path's file is there (in the zip or not)
bool read_host(const std::string &host, std::vector<uint8_t> &out, size_t most = ~size_t(0));   // a host path's file, whole or its first bytes
// a host path's file where it lies, for as long as the result is held: its bytes are read as they are used, and take no
// memory of this process's own. nullptr: none
std::shared_ptr<const void> map_host(const std::string &host, const uint8_t *&data, size_t &size);
// a folder of the game's read into Windows' file cache, from a thread of ours: a program that loads its sounds on the
// thread its rules run on stops them while a hard disk looks for each (VPMU_ELF_READ_AHEAD=<folder>)
void read_ahead(const std::string &linux_dir);
void set_upper(const std::string &host_dir);  // where the program's writes go
void set_program_path(const std::string &linux_path);  // /proc/self/exe
void add_map(const std::string &linux_prefix, const std::string &host_dir);
std::string &cwd();
// file descriptors, for stdio
int fd_open(const char *path, int flags);
int64_t fd_read(int fd, void *buf, size_t n);
int64_t fd_write(int fd, const void *buf, size_t n);
int64_t fd_seek(int fd, int64_t off, int whence);
int fd_close(int fd);
bool fd_valid(int fd);
bool fd_is_tty(int fd);      // a serial line to a board
int fd_pipe(int *fds);
// a descriptor of the host's own making: its reads and writes go to d
struct fd_device {
	enum class what { other, event, timer, epoll };
	const what is;   // (the library is built without type information)
	explicit fd_device(what w = what::other) : is(w) {}
	virtual ~fd_device() {}
	virtual int64_t read(void *buf, size_t n) = 0;
	virtual int64_t write(const void *buf, size_t n) = 0;
};
int fd_of_device(std::shared_ptr<fd_device> d, int flags);
std::shared_ptr<fd_device> fd_device_of(int fd);   // nullptr: it is none
uintptr_t fd_socket(int fd);                       // its Windows socket; INVALID_SOCKET: it is none
// who hears of a socket being read from (before the read), of one that takes no more now, and of a close
enum class fd_use { read, full, close };
void tell_fd_use(void (*told)(int fd, fd_use what));
std::string root_dir();   // set_root's
void register_files();
void register_stdio();
char *dup_string(const char *s, size_t n); // in the program's heap
void *libc_malloc(size_t n);
void *libc_realloc(void *p, size_t n);
void libc_free(void *p);
// this thread's blocks of 64 KB and more, while it watches (nullptr: no more): each on pages of its own, so that its
// memory can go and come back; and who hears of such a block being freed
struct big_block { void *at; size_t size; };
void watch_big_blocks(std::vector<big_block> *list);
void big_block_freed(void (*told)(void *at));
size_t format_time(char *out, size_t max, const char *fmt, const void *linux_tm);
void set_program_env(const std::string &k, const std::string &v);
void set_progname(const char *n);
const char *strerror_text(int e); // Linux's message for an errno

// ---- within the host

// a System V function that calls impl (Windows x64) with arg as its one argument, whatever the caller passed
void *thunk_closure(void *impl, const void *arg);
const char *nearest_symbol(module *m, const void *addr, void **sym_addr);
std::vector<std::string> program_environment(); // the environment the program starts with
char ***program_environ_slot();                  // libc's environ
void flush_all_files();                          // stdio's buffers, at exit
int libc_start_main(const void *main_fn, int argc, char **argv, const void *, const void *, const void *, void *);
constexpr int64_t k_cancel_look_ms = 200;         // a wait longer than this looks for a pthread_cancel this often
void cancel_point();                             // the thread ends here if pthread_cancel asked it to
bool cancel_asked();                             // it would
// a read of a serial line that waits for its first byte: waits for it here; false: a pthread_cancel came first (the
// caller lets go of what it holds, then cancel_point). Anything else: true at once
bool input_or_cancel(int fd);
void run_thread_exit_handlers();                 // __cxa_thread_atexit_impl's, on a thread's way out
void register_core();
void register_io();
void register_thread();
void register_math();
void register_ftdi();
void register_more();    // more of glibc, for older programs (elf_libc_more.cpp)
void register_newer();   // more of glibc, for newer libraries (elf_libc_newer.cpp)
void register_pthsem();  // GNU Pth as pthsem builds it, on fibers (elf_pthsem.cpp)
uint64_t pthsem_switches();
void register_sdl();   // the game's windows: its pictures to VPMU (elf_sdl.cpp)
// for a program whose set has none of the libraries it draws and plays with, ours in their place
bool register_av();        // SDL2, its pictures, its text and its sound (elf_av_sdl.cpp); false: the set has them
void register_av_video();  // GStreamer's part of it (elf_av_video.cpp)
void register_epoll();     // epoll, eventfd and timerfd (elf_epoll.cpp)
void register_unwind();    // libgcc_s: C++ exceptions (elf_unwind.cpp)
int cpu_count();       // the CPUs the program sees (VPMU_ELF_CPUS, elf_libc_core.cpp)
void start_profile();   // VPMU_ELF_PROFILE=1: where the time goes, in the log (elf_profile.cpp)
void faster_sdl_blits(module *sdl);  // SDL2's slowest blitter, ours instead when the same (elf_sdl_blit.cpp)
// the pictures a game keeps loaded, packed while they are not drawn (elf_sdl_pictures.cpp)
void *picture_from_file(void *create, void *query, void *renderer, const char *path); // IMG_LoadTexture, SDL_QueryTexture
void picture_drawn(void *texture);        // before each draw
void picture_written(void *texture);      // before the game changes it
void pictures_after_present(void *renderer);
bool picture_fault(const void *at);       // a fault there: true when it was a packed picture, back now
// /dev/dsp, OSS's sound device, over waveOut (elf_dsp.cpp)
struct dsp_device;
std::shared_ptr<dsp_device> dsp_open();
int64_t dsp_write(dsp_device &d, const void *buf, size_t n);
int dsp_ioctl(dsp_device &d, uint64_t req, void *arg);

// ---- the log and errors

void log(const char *fmt, ...);
[[noreturn]] void fatal(const char *fmt, ...);
int &linux_errno(); // the calling thread's errno, in Linux's numbers
inline int fail(int e) { linux_errno() = e; return -1; }
int errno_from_windows(unsigned long win_error);
int errno_from_crt(int e);
uint64_t now_ns_monotonic();

// Linux's errno numbers the host sets
enum {
	L_EPERM = 1, L_ENOENT = 2, L_ESRCH = 3, L_EINTR = 4, L_EIO = 5, L_ENXIO = 6, L_E2BIG = 7, L_ENOEXEC = 8,
	L_EBADF = 9, L_ECHILD = 10, L_EAGAIN = 11, L_ENOMEM = 12, L_EACCES = 13, L_EFAULT = 14, L_EBUSY = 16,
	L_EEXIST = 17, L_EXDEV = 18, L_ENODEV = 19, L_ENOTDIR = 20, L_EISDIR = 21, L_EINVAL = 22, L_ENFILE = 23,
	L_EMFILE = 24, L_ENOTTY = 25, L_EFBIG = 27, L_ENOSPC = 28, L_ESPIPE = 29, L_EROFS = 30, L_EMLINK = 31,
	L_EPIPE = 32, L_EDOM = 33, L_ERANGE = 34, L_EDEADLK = 35, L_ENAMETOOLONG = 36, L_ENOSYS = 38,
	L_ENOTEMPTY = 39, L_ELOOP = 40, L_ENODATA = 61, L_ETIME = 62, L_EOVERFLOW = 75, L_EILSEQ = 84,
	L_ENOTSOCK = 88, L_EDESTADDRREQ = 89, L_EMSGSIZE = 90, L_EPROTOTYPE = 91, L_ENOPROTOOPT = 92,
	L_EPROTONOSUPPORT = 93, L_EOPNOTSUPP = 95, L_EAFNOSUPPORT = 97, L_EADDRINUSE = 98, L_EADDRNOTAVAIL = 99,
	L_ENETDOWN = 100, L_ENETUNREACH = 101, L_ECONNABORTED = 103, L_ECONNRESET = 104, L_ENOBUFS = 105,
	L_EISCONN = 106, L_ENOTCONN = 107, L_ETIMEDOUT = 110, L_ECONNREFUSED = 111, L_EHOSTUNREACH = 113,
	L_EALREADY = 114, L_EINPROGRESS = 115, L_ECANCELED = 125,
};

} // namespace elf_host
