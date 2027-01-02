// license:BSD-3-Clause

// libspooky_host.so -- preloaded (LD_PRELOAD) under a Spooky Pinball Unity game's own Linux player, byte for byte as
// Spooky ships it, by the library (spooky_pinmame.cpp). It answers, BELOW the game, what the cabinet's Linux would:
//
//   1. The cabinet's /game. The game names its files by absolute /game paths; every file call with such a path
//      (open, stat, opendir, mkdir, rename, ...) is given the set's folder instead: SPOOKY_HOST_GAME_ROOT is /game,
//      SPOOKY_HOST_CODE (when set) is /game/code. Other paths are left alone. A game that names a function of the C
//      library itself (DllImport("libc"): Beetlejuice's rename) has Mono look it up in that library, past this one:
//      Mono's reference to dlsym is pointed here too, and is given this library's function of that name.
//   2. The board's serial device. A device named in SPOOKY_HOST_LINKS is a pseudo-terminal (so Mono's serial
//      port gets a real tty: termios, poll) whose other end a thread of ours carries over TCP to the library,
//      first sending the link's token. Its modem lines (TIOCMGET/SET/BIS/BIC) and what it still has to send
//      (TIOCOUTQ) are answered here, as a tty pair has neither, and it takes the game's bytes at the line's pace.
//      The host's own serial ports (/dev/ttyS*, ttyUSB*, ttyACM*, ttyAMA*, /dev/serial/) and any other /dev/spooky*
//      are not there for the game: a device the cabinet has and this machine does not.
//   3. Programs. Nothing the game starts runs: the cabinet's shell commands (bash -c "touch ...", a reboot) are
//      logged and end at once with exit code 0, as on the Windows host (its inert /bin/bash); one that holds a text
//      SPOOKY_HOST_SHELL lists prints the answer beside it. An exec in the game's own process fails instead (ENOENT),
//      so the game never stops being the game.
//   4. The machine's end. SPOOKY_HOST_LIFELINE is a pipe whose other end the library holds: when it closes (the
//      library stops the game, or its process is gone), the game's whole process group ends.
//   5. The frame rate while the game loads (as the Windows host does, spooky_host.cpp): with SPOOKY_HOST_LOADED, until
//      the game logs a line that holds it, Application.targetFrameRate is the loading rate, not the slower one the
//      game asks for (Evil Dead loads its sounds one a frame). Unity's player (UnityPlayer.so, which the game's own
//      program needs, so it is in by the time this library starts) finds Mono's functions with dlsym: its own
//      reference to dlsym is pointed here, so no other library's lookups change; it is given the host's
//      mono_add_internal_call, which registers the host's two internal calls in place of Unity's and calls Unity's.
//
//   SPOOKY_HOST_LINKS   "/dev/WARDEN=tcp:127.0.0.1:49070@11520#token;..."  (@bps: the UART's pace for the game's
//                       bytes, optional; #token: the first line sent on the link, optional)
//   SPOOKY_HOST_CODE_WRITES  "config;...": folders of /game/code the game writes in, which are /game's all the same
//   SPOOKY_HOST_SHELL   "uname -r=5.10.0-19-amd64;...": a command that holds the text prints the answer
//   SPOOKY_HOST_LOG     log file;  SPOOKY_HOST_TRACE=1 also logs every /game path mapped
//   SPOOKY_HOST_LOADED  a text of the line the game logs once it has loaded (the library's, from spooky.c); none: off
//   SPOOKY_HOST_LOAD_FPS  the loading rate: 240 frames a second when not given, -1 as many as it can, 0 off
//   SPOOKY_HOST_SIZE    "1280x720", with SPOOKY_HOST_PARK: the program's window that big and never full screen (section 6)
//   SPOOKY_HOST_SCREEN  "3286x768": the game with no window system, on a screen that big (godot_screen.c)
//   SPOOKY_HOST_SCREEN_CPU  1, with it: also when only a driver that draws on the CPU is there
//   SPOOKY_HOST_SCREEN_HZ  the refresh rate of the game's screen: the cabinet's 60 when not given, 0 the user's screen's
//                       (a game that follows its screen draws at this rate, or at a half or less of it as it asks)
//
//   6. The LCD's frames (SPOOKY_HOST_FRAMES), read at the game's buffer swap as the Windows host does, and the game's
//      window on no screen at all (SPOOKY_HOST_SCREEN) or parked off every monitor (SPOOKY_HOST_WINDOW=show keeps it):
//      section 6.
//
// The FAST games' Godot starts under it too (src/fast/fast_linux.cpp), for 2 (no port of this machine's), 3 and 4, and
// with SPOOKY_HOST_PARK=1 for the window alone: VPMU's extension takes that engine's pictures. The dlsym pointed here
// is then the program's own, as Godot is one program that opens libX11 itself.

#define _GNU_SOURCE
#include "godot_screen.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <dlfcn.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <link.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/types.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

#define EXPORT __attribute__((visibility("default")))
#define REAL(name) ((__typeof__(&name))real_of(#name, (void **)&real_##name))

// --- the real functions, found once
static void *real_of(const char *name, void **slot)
{
	if (!*slot) *slot = dlsym(RTLD_NEXT, name);
	return *slot;
}

// --- settings and the log
static char g_root[PATH_MAX], g_code[PATH_MAX];
static char g_code_writes[256];   // "config;..."
static char g_shell[1024];        // "text in the command=answer;..."
static int g_trace;
static int g_log = -1;
static pid_t g_game_pid;
static struct timespec g_t0;
static pthread_mutex_t g_log_mu = PTHREAD_MUTEX_INITIALIZER;
static int (*real_open)(const char *, int, ...);

static void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void logf_(const char *fmt, ...)
{
	if (g_log < 0) return;
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	char line[1200];
	int n = snprintf(line, sizeof line, "%9.3f [%ld] ", (t.tv_sec - g_t0.tv_sec) + (t.tv_nsec - g_t0.tv_nsec) / 1e9, (long)getpid());
	va_list ap;
	va_start(ap, fmt);
	n += vsnprintf(line + n, sizeof line - (size_t)n - 1, fmt, ap);
	va_end(ap);
	if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
	line[n++] = '\n';
	pthread_mutex_lock(&g_log_mu);
	ssize_t w = write(g_log, line, (size_t)n);
	(void)w;
	pthread_mutex_unlock(&g_log_mu);
}

// a path below /game/code (from its '/' on) in one of the folders the game writes in
static int code_write(const char *rest)
{
	if (rest[0] != '/') return 0;
	for (const char *w = g_code_writes; *w;) {
		const char *end = strchr(w, ';');
		const size_t n = end ? (size_t)(end - w) : strlen(w);
		if (n && strncmp(rest + 1, w, n) == 0 && (rest[1 + n] == '\0' || rest[1 + n] == '/')) return 1;
		w += n + (end != NULL);
	}
	return 0;
}

// --- 1. /game: the set's folder in place of the cabinet's. buf holds the new path when one is made
static const char *map_path(const char *p, char *buf, size_t n)
{
	if (!p || p[0] != '/' || !g_root[0]) return p;
	const char *q = p;
	while (q[1] == '/') q++;   // "//game" too (Unity's file:////game/... URLs)
	if (strncmp(q, "/game", 5) != 0 || (q[5] != '\0' && q[5] != '/')) return p;
	const char *rest = q + 5;
	if (g_code[0] && strncmp(rest, "/code", 5) == 0 && (rest[5] == '\0' || rest[5] == '/') && !code_write(rest + 5))
		snprintf(buf, n, "%s%s", g_code, rest + 5);
	else
		snprintf(buf, n, "%s%s", g_root, rest);
	if (g_trace) logf_("[map] %s -> %s", p, buf);
	return buf;
}
#define MAPPED(var, p) char var##_buf[PATH_MAX + 64]; const char *var = map_path((p), var##_buf, sizeof var##_buf)

// --- 2. the board's serial devices
#define MAX_LINKS 4
#define MAX_PORTS 16
struct link { char dev[64], host[64]; int port; int bps; char token[96]; };
static struct link g_links[MAX_LINKS];
static int g_link_count;
// busy_until: when the game's bytes so far have left a paced line's wire
struct port { int slave; int master; int modem; int used; const struct link *link; double busy_until; };
static struct port g_ports[MAX_PORTS];
static pthread_mutex_t g_ports_mu = PTHREAD_MUTEX_INITIALIZER;

static void parse_links(const char *s)
{
	while (s && *s && g_link_count < MAX_LINKS) {
		const char *end = strchr(s, ';');
		const size_t len = end ? (size_t)(end - s) : strlen(s);
		char one[256];
		snprintf(one, sizeof one, "%.*s", (int)len, s);
		struct link *l = &g_links[g_link_count];
		memset(l, 0, sizeof *l);
		char *eq = strchr(one, '=');
		if (eq && strncmp(eq + 1, "tcp:", 4) == 0) {
			*eq = '\0';
			snprintf(l->dev, sizeof l->dev, "%.*s", (int)sizeof l->dev - 1, one);
			char *addr = eq + 5, *hash = strchr(addr, '#'), *at, *colon;
			if (hash) { *hash = '\0'; snprintf(l->token, sizeof l->token, "%.*s", (int)sizeof l->token - 1, hash + 1); }
			at = strchr(addr, '@');
			if (at) { *at = '\0'; l->bps = atoi(at + 1); }
			colon = strrchr(addr, ':');
			if (colon) { *colon = '\0'; l->port = atoi(colon + 1); }
			snprintf(l->host, sizeof l->host, "%.*s", (int)sizeof l->host - 1, addr);
			if (l->dev[0] && l->port > 0) g_link_count++;
		}
		s = end ? end + 1 : NULL;
	}
}

static const struct link *link_for(const char *path)
{
	for (int i = 0; path && i < g_link_count; i++)
		if (strcmp(path, g_links[i].dev) == 0) return &g_links[i];
	return NULL;
}

// a device the cabinet has and this machine must not give the game
static int hidden_device(const char *p)
{
	if (strncmp(p, "/dev/serial/", 12) == 0 || strncmp(p, "/dev/spooky", 11) == 0) return 1;
	static const char *const tty[] = { "/dev/ttyS", "/dev/ttyUSB", "/dev/ttyACM", "/dev/ttyAMA" };
	for (size_t i = 0; i < sizeof tty / sizeof tty[0]; i++)
		if (strncmp(p, tty[i], strlen(tty[i])) == 0) return 1;
	return 0;
}

static struct port *port_of(int fd)
{
	for (int i = 0; i < MAX_PORTS; i++)
		if (g_ports[i].used && g_ports[i].slave == fd) return &g_ports[i];
	return NULL;
}

static double now_s(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

struct bridge { int master; const struct link *link; };

// the pseudo-terminal's master <-> the library's TCP port, until either end closes
static void *bridge_thread(void *arg)
{
	struct bridge b = *(struct bridge *)arg;
	free(arg);
	int s = -1;
	for (int tries = 0; tries < 40 && s < 0; tries++) {
		s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
		struct sockaddr_in a;
		memset(&a, 0, sizeof a);
		a.sin_family = AF_INET;
		a.sin_port = htons((uint16_t)b.link->port);
		inet_pton(AF_INET, b.link->host, &a.sin_addr);
		if (connect(s, (struct sockaddr *)&a, sizeof a) != 0) { close(s); s = -1; usleep(50000); }
	}
	if (s < 0) { logf_("[serial] %s: the link at %s:%d does not answer", b.link->dev, b.link->host, b.link->port); close(b.master); return NULL; }
	int one = 1;
	setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
	if (b.link->token[0]) {
		char line[128];
		const int n = snprintf(line, sizeof line, "%s\n", b.link->token);
		if (send(s, line, (size_t)n, MSG_NOSIGNAL) != n) { close(s); close(b.master); return NULL; }
	}
	logf_("[serial] %s: linked to %s:%d", b.link->dev, b.link->host, b.link->port);
	unsigned char buf[4096];
	for (;;) {
		struct pollfd p[2] = { { b.master, POLLIN, 0 }, { s, POLLIN, 0 } };
		if (poll(p, 2, 200) < 0) { if (errno == EINTR) continue; break; }
		if (p[0].revents & (POLLIN | POLLHUP | POLLERR)) {
			const ssize_t n = read(b.master, buf, sizeof buf);
			if (n <= 0) break;   // EIO: the game closed its end
			if (send(s, buf, (size_t)n, MSG_NOSIGNAL) != n) break;   // at once: write() below keeps the line's pace
		}
		if (p[1].revents & (POLLIN | POLLHUP | POLLERR)) {
			const ssize_t n = recv(s, buf, sizeof buf, 0);
			if (n <= 0) break;   // the library closed the link
			for (ssize_t done = 0; done < n;) {
				const ssize_t w = write(b.master, buf + done, (size_t)(n - done));
				if (w < 0 && errno == EINTR) continue;
				if (w <= 0) { done = n; break; }
				done += w;
			}
		}
	}
	close(s);
	pthread_mutex_lock(&g_ports_mu);
	for (int i = 0; i < MAX_PORTS; i++)
		if (g_ports[i].used && g_ports[i].master == b.master) g_ports[i].used = 0;
	pthread_mutex_unlock(&g_ports_mu);
	close(b.master);
	logf_("[serial] %s: the link is closed", b.link->dev);
	return NULL;
}

static int serial_open(const struct link *l, int flags)
{
	const int m = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
	char name[64];
	if (m < 0 || grantpt(m) != 0 || unlockpt(m) != 0 || ptsname_r(m, name, sizeof name) != 0) {
		const int e = errno;
		if (m >= 0) close(m);
		errno = e ? e : EIO;
		return -1;
	}
	struct termios t;
	if (tcgetattr(m, &t) == 0) { cfmakeraw(&t); tcsetattr(m, TCSANOW, &t); }
	const int s = REAL(open)(name, (flags & ~(O_CREAT | O_TRUNC | O_EXCL)) | O_NOCTTY);
	if (s < 0) { const int e = errno; close(m); errno = e; return -1; }
	if (tcgetattr(s, &t) == 0) { cfmakeraw(&t); tcsetattr(s, TCSANOW, &t); }
	pthread_mutex_lock(&g_ports_mu);
	struct port *slot = NULL;
	for (int i = 0; i < MAX_PORTS && !slot; i++)
		if (!g_ports[i].used) slot = &g_ports[i];
	if (slot) { slot->slave = s; slot->master = m; slot->modem = 0; slot->busy_until = 0; slot->used = 1; slot->link = l; }
	pthread_mutex_unlock(&g_ports_mu);
	struct bridge *b = malloc(sizeof *b);
	pthread_t th;
	if (!slot || !b || (b->master = m, b->link = l, pthread_create(&th, NULL, bridge_thread, b)) != 0) {
		free(b);
		close(s);
		close(m);
		if (slot) slot->used = 0;
		errno = EIO;
		return -1;
	}
	pthread_detach(th);
	logf_("[serial] open %s (flags %#x): pseudo-terminal %s", l->dev, (unsigned)flags, name);
	return s;
}

// a board's device opened as a stream (Heighway Pinball's Alien: each line once to write and once to read): a line the
// program has open already is the same line, its pseudo-terminal once more
static FILE *serial_fopen(const struct link *l, const char *mode)
{
	const int flags = strchr(mode, '+') ? O_RDWR : mode[0] == 'r' ? O_RDONLY : O_WRONLY;
	int s = -1;
	pthread_mutex_lock(&g_ports_mu);
	for (int i = 0; i < MAX_PORTS && s < 0; i++) {
		char name[64];
		if (g_ports[i].used && g_ports[i].link == l && ptsname_r(g_ports[i].master, name, sizeof name) == 0) s = REAL(open)(name, flags | O_NOCTTY);
	}
	pthread_mutex_unlock(&g_ports_mu);
	if (s >= 0) logf_("[serial] fopen %s (%s): the line that is open already", l->dev, mode);
	else {
		s = serial_open(l, flags);
		if (s < 0) return NULL;
		pthread_mutex_lock(&g_ports_mu);
		struct port *pt = port_of(s);
		if (pt) pt->slave = -1;   // fclose closes it past close() below
		pthread_mutex_unlock(&g_ports_mu);
	}
	FILE *f = fdopen(s, mode);
	if (!f) { const int e = errno; close(s); errno = e; }
	return f;
}

// open's common part: the board's device, a hidden one, or the path (mapped)
static int open_common(int dirfd, const char *p, int flags, mode_t mode, int at)
{
	if (p && p[0] == '/') {
		const struct link *l = link_for(p);
		if (l) return serial_open(l, flags);
		if (hidden_device(p)) { logf_("[serial] open %s: no link (not fitted)", p); errno = ENOENT; return -1; }
	}
	MAPPED(q, p);
	static int (*real_openat)(int, const char *, int, ...);
	if (at) return REAL(openat)(dirfd, q, flags, mode);
	return REAL(open)(q, flags, mode);
}

static mode_t mode_of(int flags, va_list ap)
{
	return (flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE ? (mode_t)va_arg(ap, int) : 0;
}

EXPORT int open(const char *p, int flags, ...)
{
	va_list ap; va_start(ap, flags); const mode_t m = mode_of(flags, ap); va_end(ap);
	return open_common(AT_FDCWD, p, flags, m, 0);
}
EXPORT int open64(const char *p, int flags, ...)
{
	va_list ap; va_start(ap, flags); const mode_t m = mode_of(flags, ap); va_end(ap);
	return open_common(AT_FDCWD, p, flags | O_LARGEFILE, m, 0);
}
EXPORT int openat(int d, const char *p, int flags, ...)
{
	va_list ap; va_start(ap, flags); const mode_t m = mode_of(flags, ap); va_end(ap);
	return open_common(d, p, flags, m, 1);
}
EXPORT int openat64(int d, const char *p, int flags, ...)
{
	va_list ap; va_start(ap, flags); const mode_t m = mode_of(flags, ap); va_end(ap);
	return open_common(d, p, flags | O_LARGEFILE, m, 1);
}
EXPORT int __open_2(const char *p, int flags) { return open_common(AT_FDCWD, p, flags, 0, 0); }
EXPORT int __open64_2(const char *p, int flags) { return open_common(AT_FDCWD, p, flags | O_LARGEFILE, 0, 0); }
EXPORT int __openat_2(int d, const char *p, int flags) { return open_common(d, p, flags, 0, 1); }
EXPORT int __openat64_2(int d, const char *p, int flags) { return open_common(d, p, flags | O_LARGEFILE, 0, 1); }
EXPORT int creat(const char *p, mode_t m) { return open_common(AT_FDCWD, p, O_CREAT | O_WRONLY | O_TRUNC, m, 0); }
EXPORT int creat64(const char *p, mode_t m) { return open_common(AT_FDCWD, p, O_CREAT | O_WRONLY | O_TRUNC | O_LARGEFILE, m, 0); }

EXPORT int close(int fd)
{
	static int (*real_close)(int);
	pthread_mutex_lock(&g_ports_mu);
	struct port *pt = port_of(fd);
	if (pt) pt->slave = -1;   // its bridge ends when the master sees the end
	pthread_mutex_unlock(&g_ports_mu);
	return REAL(close)(fd);
}

// A paced line is a UART with a 4 KB driver buffer, as on the Windows host: a write returns once its bytes fit in the
// buffer. A pseudo-terminal alone takes some 20 KB before a write waits: the lights at the start of a ball were two seconds
// ahead of the board, and a coil's on and off, queued behind them, reached it in one piece. Scooby-Doo served no ball
#define LINE_BUFFER 4096
static ssize_t (*real_write)(int, const void *, size_t);   // found at the start: a signal's handler may write

// n more bytes (fewer than 0: bytes that were not taken) for a paced line; the seconds until they fit in its buffer
static double line_takes(int fd, double n)
{
	double wait = 0;
	pthread_mutex_lock(&g_ports_mu);
	struct port *pt = port_of(fd);
	if (pt && pt->link->bps > 0) {
		const double now = now_s();
		if (pt->busy_until < now) pt->busy_until = now;
		pt->busy_until += n / pt->link->bps;
		wait = pt->busy_until - now - (double)LINE_BUFFER / pt->link->bps;
	}
	pthread_mutex_unlock(&g_ports_mu);
	return wait;
}

EXPORT ssize_t write(int fd, const void *buf, size_t n)
{
	// without the lock: every other file's writes come by here too, also in a child just forked
	int ours = 0;
	for (int i = 0; i < MAX_PORTS && fd >= 0 && !ours; i++)
		ours = __atomic_load_n(&g_ports[i].used, __ATOMIC_ACQUIRE) && __atomic_load_n(&g_ports[i].slave, __ATOMIC_RELAXED) == fd;
	if (!ours || !n) return REAL(write)(fd, buf, n);
	const double wait = line_takes(fd, (double)n);
	if (wait > 0) {
		struct timespec t = { (time_t)wait, (long)((wait - (double)(time_t)wait) * 1e9) };
		while (nanosleep(&t, &t) != 0 && errno == EINTR) { }
	}
	const ssize_t w = REAL(write)(fd, buf, n);
	const int e = errno;
	if (w < (ssize_t)n) line_takes(fd, (double)(w > 0 ? w : 0) - (double)n);
	errno = e;
	return w;
}

EXPORT int ioctl(int fd, unsigned long req, ...)
{
	static int (*real_ioctl)(int, unsigned long, ...);
	va_list ap;
	va_start(ap, req);
	void *arg = va_arg(ap, void *);
	va_end(ap);
	if (req == TIOCMGET || req == TIOCMSET || req == TIOCMBIS || req == TIOCMBIC) {
		pthread_mutex_lock(&g_ports_mu);
		struct port *pt = port_of(fd);
		if (pt && arg) {
			int *v = (int *)arg;
			if (req == TIOCMGET) *v = pt->modem | TIOCM_DSR | TIOCM_CTS | TIOCM_CAR;
			else if (req == TIOCMSET) pt->modem = *v & (TIOCM_DTR | TIOCM_RTS);
			else if (req == TIOCMBIS) pt->modem |= *v & (TIOCM_DTR | TIOCM_RTS);
			else pt->modem &= ~(*v & (TIOCM_DTR | TIOCM_RTS));
			pthread_mutex_unlock(&g_ports_mu);
			return 0;
		}
		pthread_mutex_unlock(&g_ports_mu);
	}
	if (req == TIOCOUTQ) {
		// a pseudo-terminal says 0 always. Beetlejuice sends its next light once the line is empty: told so each time, it
		// filled the line, and its other commands to the board ran into their time limit and were lost
		pthread_mutex_lock(&g_ports_mu);
		struct port *pt = port_of(fd);
		int n = 0;
		const int ours = pt && arg && pt->link->bps > 0;
		if (ours) {
			const double left = pt->busy_until - now_s();
			if (left > 0) n = (int)(left * pt->link->bps);
			*(int *)arg = n;
		}
		pthread_mutex_unlock(&g_ports_mu);
		if (ours) return 0;
	}
	return REAL(ioctl)(fd, req, arg);
}

// --- 1. the other file calls with a path. A linked device is there: stat has this machine's /dev/null for it, a device too
#define STATTED(var, p) char var##_buf[PATH_MAX + 64]; const char *var = link_for(p) ? "/dev/null" : map_path((p), var##_buf, sizeof var##_buf)
EXPORT FILE *fopen(const char *p, const char *m) { static FILE *(*real_fopen)(const char *, const char *); if (link_for(p)) return serial_fopen(link_for(p), m); MAPPED(q, p); return REAL(fopen)(q, m); }
EXPORT FILE *fopen64(const char *p, const char *m) { static FILE *(*real_fopen64)(const char *, const char *); if (link_for(p)) return serial_fopen(link_for(p), m); MAPPED(q, p); return REAL(fopen64)(q, m); }
EXPORT FILE *freopen(const char *p, const char *m, FILE *f) { static FILE *(*real_freopen)(const char *, const char *, FILE *); MAPPED(q, p); return REAL(freopen)(q, m, f); }
EXPORT FILE *freopen64(const char *p, const char *m, FILE *f) { static FILE *(*real_freopen64)(const char *, const char *, FILE *); MAPPED(q, p); return REAL(freopen64)(q, m, f); }

EXPORT int stat(const char *p, struct stat *st) { static int (*real_stat)(const char *, struct stat *); STATTED(q, p); return REAL(stat)(q, st); }
EXPORT int lstat(const char *p, struct stat *st) { static int (*real_lstat)(const char *, struct stat *); STATTED(q, p); return REAL(lstat)(q, st); }
EXPORT int stat64(const char *p, struct stat64 *st) { static int (*real_stat64)(const char *, struct stat64 *); STATTED(q, p); return REAL(stat64)(q, st); }
EXPORT int lstat64(const char *p, struct stat64 *st) { static int (*real_lstat64)(const char *, struct stat64 *); STATTED(q, p); return REAL(lstat64)(q, st); }
EXPORT int fstatat(int d, const char *p, struct stat *st, int f) { static int (*real_fstatat)(int, const char *, struct stat *, int); MAPPED(q, p); return REAL(fstatat)(d, q, st, f); }
EXPORT int fstatat64(int d, const char *p, struct stat64 *st, int f) { static int (*real_fstatat64)(int, const char *, struct stat64 *, int); MAPPED(q, p); return REAL(fstatat64)(d, q, st, f); }
EXPORT int statx(int d, const char *p, int f, unsigned int mask, struct statx *st) { static int (*real_statx)(int, const char *, int, unsigned int, struct statx *); STATTED(q, p); return REAL(statx)(d, q, f, mask, st); }

// glibc before 2.33 had programs call these for stat (Unity's and Mono's builds are older)
static void *real_xstat_of(const char *name, void **slot)
{
	if (!*slot) *slot = dlsym(RTLD_NEXT, name);
	if (!*slot) *slot = dlvsym(RTLD_NEXT, name, "GLIBC_2.2.5");
	return *slot;
}
#define REALX(name, type) ((type)real_xstat_of(#name, (void **)&real_##name))
EXPORT int __xstat(int v, const char *p, struct stat *st) { static void *real___xstat; STATTED(q, p); int (*f)(int, const char *, struct stat *) = REALX(__xstat, int (*)(int, const char *, struct stat *)); if (f) return f(v, q, st); return stat(q, st); }
EXPORT int __lxstat(int v, const char *p, struct stat *st) { static void *real___lxstat; STATTED(q, p); int (*f)(int, const char *, struct stat *) = REALX(__lxstat, int (*)(int, const char *, struct stat *)); if (f) return f(v, q, st); return lstat(q, st); }
EXPORT int __xstat64(int v, const char *p, struct stat64 *st) { static void *real___xstat64; STATTED(q, p); int (*f)(int, const char *, struct stat64 *) = REALX(__xstat64, int (*)(int, const char *, struct stat64 *)); if (f) return f(v, q, st); return stat64(q, st); }
EXPORT int __lxstat64(int v, const char *p, struct stat64 *st) { static void *real___lxstat64; STATTED(q, p); int (*f)(int, const char *, struct stat64 *) = REALX(__lxstat64, int (*)(int, const char *, struct stat64 *)); if (f) return f(v, q, st); return lstat64(q, st); }
EXPORT int __fxstatat(int v, int d, const char *p, struct stat *st, int fl) { static void *real___fxstatat; MAPPED(q, p); int (*f)(int, int, const char *, struct stat *, int) = REALX(__fxstatat, int (*)(int, int, const char *, struct stat *, int)); if (f) return f(v, d, q, st, fl); return fstatat(d, q, st, fl); }
EXPORT int __fxstatat64(int v, int d, const char *p, struct stat64 *st, int fl) { static void *real___fxstatat64; MAPPED(q, p); int (*f)(int, int, const char *, struct stat64 *, int) = REALX(__fxstatat64, int (*)(int, int, const char *, struct stat64 *, int)); if (f) return f(v, d, q, st, fl); return fstatat64(d, q, st, fl); }

EXPORT int access(const char *p, int m) { static int (*real_access)(const char *, int); if (link_for(p)) return 0; MAPPED(q, p); return REAL(access)(q, m); }
EXPORT int faccessat(int d, const char *p, int m, int f) { static int (*real_faccessat)(int, const char *, int, int); MAPPED(q, p); return REAL(faccessat)(d, q, m, f); }
EXPORT int euidaccess(const char *p, int m) { static int (*real_euidaccess)(const char *, int); MAPPED(q, p); return REAL(euidaccess)(q, m); }
EXPORT int eaccess(const char *p, int m) { static int (*real_eaccess)(const char *, int); MAPPED(q, p); return REAL(eaccess)(q, m); }

EXPORT DIR *opendir(const char *p) { static DIR *(*real_opendir)(const char *); MAPPED(q, p); return REAL(opendir)(q); }
EXPORT int scandir(const char *p, struct dirent ***list, int (*sel)(const struct dirent *), int (*cmp)(const struct dirent **, const struct dirent **))
{ static int (*real_scandir)(const char *, struct dirent ***, int (*)(const struct dirent *), int (*)(const struct dirent **, const struct dirent **)); MAPPED(q, p); return REAL(scandir)(q, list, sel, cmp); }
EXPORT int scandir64(const char *p, struct dirent64 ***list, int (*sel)(const struct dirent64 *), int (*cmp)(const struct dirent64 **, const struct dirent64 **))
{ static int (*real_scandir64)(const char *, struct dirent64 ***, int (*)(const struct dirent64 *), int (*)(const struct dirent64 **, const struct dirent64 **)); MAPPED(q, p); return REAL(scandir64)(q, list, sel, cmp); }
EXPORT int mkdir(const char *p, mode_t m) { static int (*real_mkdir)(const char *, mode_t); MAPPED(q, p); return REAL(mkdir)(q, m); }
EXPORT int mkdirat(int d, const char *p, mode_t m) { static int (*real_mkdirat)(int, const char *, mode_t); MAPPED(q, p); return REAL(mkdirat)(d, q, m); }
EXPORT int rmdir(const char *p) { static int (*real_rmdir)(const char *); MAPPED(q, p); return REAL(rmdir)(q); }
EXPORT int unlink(const char *p) { static int (*real_unlink)(const char *); MAPPED(q, p); return REAL(unlink)(q); }
EXPORT int unlinkat(int d, const char *p, int f) { static int (*real_unlinkat)(int, const char *, int); MAPPED(q, p); return REAL(unlinkat)(d, q, f); }
EXPORT int rename(const char *a, const char *b) { static int (*real_rename)(const char *, const char *); MAPPED(qa, a); MAPPED(qb, b); return REAL(rename)(qa, qb); }
EXPORT int renameat(int da, const char *a, int db, const char *b) { static int (*real_renameat)(int, const char *, int, const char *); MAPPED(qa, a); MAPPED(qb, b); return REAL(renameat)(da, qa, db, qb); }
EXPORT int renameat2(int da, const char *a, int db, const char *b, unsigned int f) { static int (*real_renameat2)(int, const char *, int, const char *, unsigned int); MAPPED(qa, a); MAPPED(qb, b); return REAL(renameat2)(da, qa, db, qb, f); }
EXPORT int link(const char *a, const char *b) { static int (*real_link)(const char *, const char *); MAPPED(qa, a); MAPPED(qb, b); return REAL(link)(qa, qb); }
EXPORT int linkat(int da, const char *a, int db, const char *b, int f) { static int (*real_linkat)(int, const char *, int, const char *, int); MAPPED(qa, a); MAPPED(qb, b); return REAL(linkat)(da, qa, db, qb, f); }
EXPORT int symlink(const char *target, const char *p) { static int (*real_symlink)(const char *, const char *); MAPPED(qt, target); MAPPED(q, p); return REAL(symlink)(qt, q); }
EXPORT int symlinkat(const char *target, int d, const char *p) { static int (*real_symlinkat)(const char *, int, const char *); MAPPED(qt, target); MAPPED(q, p); return REAL(symlinkat)(qt, d, q); }
EXPORT ssize_t readlink(const char *p, char *buf, size_t n) { static ssize_t (*real_readlink)(const char *, char *, size_t); MAPPED(q, p); return REAL(readlink)(q, buf, n); }
EXPORT ssize_t readlinkat(int d, const char *p, char *buf, size_t n) { static ssize_t (*real_readlinkat)(int, const char *, char *, size_t); MAPPED(q, p); return REAL(readlinkat)(d, q, buf, n); }
EXPORT char *realpath(const char *p, char *out) { static char *(*real_realpath)(const char *, char *); MAPPED(q, p); return REAL(realpath)(q, out); }
EXPORT char *canonicalize_file_name(const char *p) { static char *(*real_canonicalize_file_name)(const char *); MAPPED(q, p); return REAL(canonicalize_file_name)(q); }
// the forms a program built with _FORTIFY_SOURCE calls
EXPORT char *__realpath_chk(const char *p, char *out, size_t n) { static char *(*real___realpath_chk)(const char *, char *, size_t); MAPPED(q, p); return REAL(__realpath_chk)(q, out, n); }
EXPORT ssize_t __readlink_chk(const char *p, char *buf, size_t n, size_t bn) { static ssize_t (*real___readlink_chk)(const char *, char *, size_t, size_t); MAPPED(q, p); return REAL(__readlink_chk)(q, buf, n, bn); }
EXPORT ssize_t __readlinkat_chk(int d, const char *p, char *buf, size_t n, size_t bn) { static ssize_t (*real___readlinkat_chk)(int, const char *, char *, size_t, size_t); MAPPED(q, p); return REAL(__readlinkat_chk)(d, q, buf, n, bn); }
EXPORT int chdir(const char *p) { static int (*real_chdir)(const char *); MAPPED(q, p); return REAL(chdir)(q); }
EXPORT int truncate(const char *p, off_t n) { static int (*real_truncate)(const char *, off_t); MAPPED(q, p); return REAL(truncate)(q, n); }
EXPORT int truncate64(const char *p, off64_t n) { static int (*real_truncate64)(const char *, off64_t); MAPPED(q, p); return REAL(truncate64)(q, n); }
EXPORT int chmod(const char *p, mode_t m) { static int (*real_chmod)(const char *, mode_t); MAPPED(q, p); return REAL(chmod)(q, m); }
EXPORT int fchmodat(int d, const char *p, mode_t m, int f) { static int (*real_fchmodat)(int, const char *, mode_t, int); MAPPED(q, p); return REAL(fchmodat)(d, q, m, f); }
EXPORT int utime(const char *p, const struct utimbuf *t) { static int (*real_utime)(const char *, const struct utimbuf *); MAPPED(q, p); return REAL(utime)(q, t); }
EXPORT int utimes(const char *p, const struct timeval t[2]) { static int (*real_utimes)(const char *, const struct timeval *); MAPPED(q, p); return REAL(utimes)(q, t); }
EXPORT int utimensat(int d, const char *p, const struct timespec t[2], int f) { static int (*real_utimensat)(int, const char *, const struct timespec *, int); MAPPED(q, p); return REAL(utimensat)(d, q, t, f); }
EXPORT int statfs(const char *p, struct statfs *b) { static int (*real_statfs)(const char *, struct statfs *); MAPPED(q, p); return REAL(statfs)(q, b); }
EXPORT int statfs64(const char *p, struct statfs64 *b) { static int (*real_statfs64)(const char *, struct statfs64 *); MAPPED(q, p); return REAL(statfs64)(q, b); }
EXPORT int statvfs(const char *p, struct statvfs *b) { static int (*real_statvfs)(const char *, struct statvfs *); MAPPED(q, p); return REAL(statvfs)(q, b); }
EXPORT int statvfs64(const char *p, struct statvfs64 *b) { static int (*real_statvfs64)(const char *, struct statvfs64 *); MAPPED(q, p); return REAL(statvfs64)(q, b); }
EXPORT int inotify_add_watch(int fd, const char *p, uint32_t m) { static int (*real_inotify_add_watch)(int, const char *, uint32_t); MAPPED(q, p); return REAL(inotify_add_watch)(fd, q, m); }
EXPORT void *dlopen(const char *p, int f) { static void *(*real_dlopen)(const char *, int); MAPPED(q, p); return REAL(dlopen)(q, f); }

// --- 3. programs: none runs
static void log_program(const char *how, const char *path, char *const argv[])
{
	char line[1024];
	size_t n = (size_t)snprintf(line, sizeof line, "%s", path ? path : "?");
	for (int i = 1; argv && argv[i] && n < sizeof line - 1; i++)
		n += (size_t)snprintf(line + n, sizeof line - n, " %s", argv[i]);
	logf_("[shell] %s %s: not run", how, line);
}

// in the child: the answer the cabinet's shell has for this command, on its output
static void shell_answer(char *const argv[])
{
	for (const char *s = g_shell; *s;) {
		const char *end = strchr(s, ';'), *eq = strchr(s, '=');
		if (!end) end = s + strlen(s);
		if (eq && eq < end && eq > s)
			for (int i = 0; argv && argv[i]; i++) {
				const size_t len = strlen(argv[i]), n = (size_t)(eq - s);
				for (size_t k = 0; k + n <= len; k++)
					if (strncmp(argv[i] + k, s, n) == 0) {
						ssize_t w = write(1, eq + 1, (size_t)(end - eq - 1));
						(void)w;
						return;
					}
			}
		s = *end ? end + 1 : end;
	}
}

// an exec: in a child the game forked, the child ends as if the program had run and succeeded; in the game itself
// it fails, so the game goes on
static int no_exec(const char *how, const char *path, char *const argv[])
{
	log_program(how, path, argv);
	if (getpid() != g_game_pid) { shell_answer(argv); _exit(0); }
	errno = ENOENT;
	return -1;
}

EXPORT int execve(const char *p, char *const argv[], char *const envp[]) { (void)envp; return no_exec("execve", p, argv); }
EXPORT int execv(const char *p, char *const argv[]) { return no_exec("execv", p, argv); }
EXPORT int execvp(const char *p, char *const argv[]) { return no_exec("execvp", p, argv); }
EXPORT int execvpe(const char *p, char *const argv[], char *const envp[]) { (void)envp; return no_exec("execvpe", p, argv); }
EXPORT int fexecve(int fd, char *const argv[], char *const envp[]) { (void)fd; (void)envp; return no_exec("fexecve", "(a file)", argv); }
static int no_execl(const char *how, const char *p, const char *arg, va_list ap)
{
	char *argv[64];
	int n = 0;
	argv[n++] = (char *)arg;
	while (n < 63 && (argv[n] = va_arg(ap, char *)) != NULL) n++;
	argv[n] = NULL;
	return no_exec(how, p, argv);
}
EXPORT int execl(const char *p, const char *arg, ...) { va_list ap; va_start(ap, arg); const int r = no_execl("execl", p, arg, ap); va_end(ap); return r; }
EXPORT int execlp(const char *p, const char *arg, ...) { va_list ap; va_start(ap, arg); const int r = no_execl("execlp", p, arg, ap); va_end(ap); return r; }
EXPORT int execle(const char *p, const char *arg, ...) { va_list ap; va_start(ap, arg); const int r = no_execl("execle", p, arg, ap); va_end(ap); return r; }

// a spawn: a child that ends at once with exit code 0
static int no_spawn(const char *how, pid_t *pid, const char *path, char *const argv[])
{
	log_program(how, path, argv);
	const pid_t c = fork();
	if (c < 0) return errno;
	if (c == 0) _exit(0);
	if (pid) *pid = c;
	return 0;
}
EXPORT int posix_spawn(pid_t *pid, const char *p, const posix_spawn_file_actions_t *fa, const posix_spawnattr_t *at, char *const argv[], char *const envp[])
{ (void)fa; (void)at; (void)envp; return no_spawn("posix_spawn", pid, p, argv); }
EXPORT int posix_spawnp(pid_t *pid, const char *p, const posix_spawn_file_actions_t *fa, const posix_spawnattr_t *at, char *const argv[], char *const envp[])
{ (void)fa; (void)at; (void)envp; return no_spawn("posix_spawnp", pid, p, argv); }
EXPORT int system(const char *cmd)
{
	if (!cmd) return 1;
	logf_("[shell] system %s: not run", cmd);
	return 0;
}
// libproc_native.so's (src/proc/host/proc_native_linux.cpp), when it is loaded too: what a command would say, for one it
// knows (the clock's date); 0: not one
extern int vpmu_native_shell(const char *cmd, char *out, size_t size) __attribute__((weak));
EXPORT FILE *popen(const char *cmd, const char *type)
{
	static FILE *(*real_popen)(const char *, const char *);
	char said[128];
	if (vpmu_native_shell && type && type[0] == 'r' && vpmu_native_shell(cmd, said, sizeof said) && !strpbrk(said, "'\\")) {
		char echo[160];
		logf_("[shell] popen %s: %s", cmd, said);
		snprintf(echo, sizeof echo, "echo '%s'", said);   // the shell's own echo: no program runs
		return REAL(popen)(echo, type);
	}
	logf_("[shell] popen %s: not run", cmd ? cmd : "?");
	return REAL(popen)("true", type);   // a stream pclose takes; its shell runs only "true"
}

// --- 4. the machine's end
static void *lifeline_thread(void *arg)
{
	const int fd = (int)(intptr_t)arg;
	char c;
	while (read(fd, &c, 1) != 0)
		if (errno != EINTR) break;
	logf_("the machine is gone: the game ends");
	kill(0, SIGKILL);   // the game's process group: the game and whatever it forked
	return NULL;
}

// --- 5. the frame rate while the game loads
typedef void (*add_icall_fn)(const char *, const void *);
typedef void (*set_int_fn)(int);
typedef void (*internal_log_fn)(int, int, void *, void *);
static add_icall_fn real_add_icall;
static set_int_fn real_set_fps;
static internal_log_fn real_internal_log;
static char *(*p_string_to_utf8)(void *);
static void (*p_mono_free)(void *);
static void *g_mono;               // the handle Unity found Mono's functions with
static char g_load_end[256];       // SPOOKY_HOST_LOADED
static int g_load_fps = 240;
static int g_loading;              // the loading rate is on (atomic)
static int g_wanted = -2;          // the rate the game asked for; -2: none yet
static int g_main_claimed, g_main_known;
static pthread_t g_main;           // the thread that set the rate first: Unity's main one
#define LOAD_MAX_S 300.0

static double since_start(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)(t.tv_sec - g_t0.tv_sec) + (t.tv_nsec - g_t0.tv_nsec) / 1e9;
}

static int on_main(void) { return __atomic_load_n(&g_main_known, __ATOMIC_ACQUIRE) && pthread_equal(pthread_self(), g_main); }

// the rate while loading for the one the game asks for: the loading rate, unless the game's is as fast already
static int loading_rate(int want)
{
	if (want <= 0) return want;   // as many as it can (-1), or Unity's own (0)
	return g_load_fps < 0 ? -1 : want > g_load_fps ? want : g_load_fps;
}

// the game's own rate from now; on Unity's main thread
static void load_done(const char *why)
{
	if (!__atomic_exchange_n(&g_loading, 0, __ATOMIC_ACQ_REL)) return;
	const int want = __atomic_load_n(&g_wanted, __ATOMIC_RELAXED);
	if (real_set_fps && want != -2) real_set_fps(want);
	logf_("[fps] loaded (%s) at %.1f s: the game's own %d frames a second from now", why, since_start(), want);
}

static void h_set_fps(int fps)
{
	__atomic_store_n(&g_wanted, fps, __ATOMIC_RELAXED);
	int none = 0;
	if (__atomic_compare_exchange_n(&g_main_claimed, &none, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		g_main = pthread_self();
		__atomic_store_n(&g_main_known, 1, __ATOMIC_RELEASE);
	}
	if (__atomic_load_n(&g_loading, __ATOMIC_ACQUIRE) && on_main()) {
		if (since_start() > LOAD_MAX_S) load_done("time");
		else {
			logf_("[fps] the game asks for %d frames a second: %d while it loads", fps, loading_rate(fps));
			real_set_fps(loading_rate(fps));
			return;
		}
	}
	real_set_fps(fps);
}

static void h_internal_log(int type, int options, void *msg, void *obj)
{
	if (__atomic_load_n(&g_loading, __ATOMIC_ACQUIRE)) {
		if (on_main()) {
			if (since_start() > LOAD_MAX_S) load_done("time");
			else if (msg && p_string_to_utf8 && p_mono_free) {
				char *s = p_string_to_utf8(msg);
				const int end = s && strstr(s, g_load_end);
				if (s) p_mono_free(s);
				if (end) load_done("the game's log");
			}
		} else if (!__atomic_load_n(&g_main_known, __ATOMIC_ACQUIRE) && since_start() > LOAD_MAX_S) {
			__atomic_store_n(&g_loading, 0, __ATOMIC_RELEASE);   // the game never set a rate: nothing to give back
		}
	}
	real_internal_log(type, options, msg, obj);
}

static void h_add_icall(const char *name, const void *fn)
{
	if (name && fn && strcmp(name, "UnityEngine.Application::set_targetFrameRate") == 0) {
		real_set_fps = (set_int_fn)fn;
		fn = (const void *)h_set_fps;
		logf_("[fps] Application.targetFrameRate: %d frames a second (or the game's, when faster) until it logs \"%s\"", g_load_fps, g_load_end);
	} else if (name && fn && strcmp(name, "UnityEngine.DebugLogHandler::Internal_Log") == 0) {
		p_string_to_utf8 = (char *(*)(void *))dlsym(g_mono, "mono_string_to_utf8");
		p_mono_free = (void (*)(void *))dlsym(g_mono, "mono_free");
		real_internal_log = (internal_log_fn)fn;
		fn = (const void *)h_internal_log;
	}
	real_add_icall(name, fn);
}

// --- 6. the LCD's frames (the Windows host's grab, spooky_host.cpp, for Linux)
// At each buffer swap of the game's window (glXSwapBuffers, or eglSwapBuffers) the back buffer is read into one of
// two pixel buffers, and the one read at the swap before is copied into the block the library made
// (SPOOKY_HOST_FRAMES, ../spooky_frames.h: this is its writer, in C), so the game never waits for its own read.
// The game's GL state is left as it was. Unity finds GL and X11 with dlsym, which is ours (unity_dlsym): the swap
// functions it gets are these. The game's window is then parked: made override-redirect before it is first
// mapped and kept far off every monitor, so no window manager shows or focuses it; Unity still draws it.
// SPOOKY_HOST_WINDOW=show leaves the window as Unity makes it. So does Weston's window manager (WSLg's is
// Weston): Weston aborts, and takes every X client with it, on a window made override-redirect after it was made.

// the block: spooky_frames.h's Header and Slot, as they lie in memory
struct sf_slot { uint32_t seq, width, height, stride, flags, pad[3]; };
struct sf_header {
	uint32_t magic, version, slot_bytes, pad0;
	uint32_t newest, frames, pad1[2];
	struct sf_slot slot[2];
};
_Static_assert(sizeof(struct sf_slot) == 32 && sizeof(struct sf_header) == 96, "spooky_frames.h's layout");
#define SF_MAGIC 0x52465053u
#define SF_VERSION 1u
#define SF_BOTTOM_UP 1u
#define SF_DATA_OFFSET ((sizeof(struct sf_header) + 63) & ~(size_t)63)

static struct sf_header *g_block;
static int g_park;                 // park the game's window
static int g_screen;               // SPOOKY_HOST_SCREEN: the game with no window system (godot_screen.c)
static int g_park_only;            // SPOOKY_HOST_PARK: that alone, no frames; the program finds libX11 itself
static unsigned long g_parked;     // the parked window (an X11 Window); 0: none yet
static uint64_t g_swaps;

static void open_block(const char *name)
{
	if (!name || !*name) return;
	char path[128];
	snprintf(path, sizeof path, "/%s", name);
	const int fd = shm_open(path, O_RDWR, 0600);
	if (fd < 0) { logf_("[lcd] no frame block %s (%d): no frames", path, errno); return; }
	const off_t end = lseek(fd, 0, SEEK_END);
	void *p = end > 0 ? mmap(NULL, (size_t)end, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
	close(fd);
	if (p == MAP_FAILED) { logf_("[lcd] the frame block does not map (%d): no frames", errno); return; }
	struct sf_header *h = (struct sf_header *)p;
	if ((size_t)end < SF_DATA_OFFSET || __atomic_load_n(&h->magic, __ATOMIC_ACQUIRE) != SF_MAGIC || h->version != SF_VERSION
		|| (size_t)end < SF_DATA_OFFSET + 2 * (size_t)h->slot_bytes) {
		munmap(p, (size_t)end);
		logf_("[lcd] the frame block is not one of ours: no frames");
		return;
	}
	g_block = h;
}

// the writer (spooky_frames::Writer): room for a frame in the slot that is not the newest, then commit
static uint8_t *block_begin(uint32_t w, uint32_t h, uint32_t stride, int *slot)
{
	if (!g_block || (uint64_t)stride * h > g_block->slot_bytes || stride < w * 4) return NULL;
	*slot = 1 - (int)(__atomic_load_n(&g_block->newest, __ATOMIC_ACQUIRE) & 1);
	struct sf_slot *s = &g_block->slot[*slot];
	__atomic_fetch_add(&s->seq, 1, __ATOMIC_ACQ_REL);   // odd: being written
	__atomic_thread_fence(__ATOMIC_RELEASE);
	s->width = w;
	s->height = h;
	s->stride = stride;
	s->flags = SF_BOTTOM_UP;
	return (uint8_t *)g_block + SF_DATA_OFFSET + (size_t)*slot * g_block->slot_bytes;
}

static void block_commit(int slot)
{
	struct sf_slot *s = &g_block->slot[slot];
	__atomic_thread_fence(__ATOMIC_RELEASE);
	__atomic_fetch_add(&s->seq, 1, __ATOMIC_ACQ_REL);   // even: whole
	__atomic_store_n(&g_block->newest, (uint32_t)slot, __ATOMIC_RELEASE);
	__atomic_fetch_add(&g_block->frames, 1, __ATOMIC_ACQ_REL);
}

// the grabber (spooky_grab_gl.h): plain OpenGL 3.2 core
typedef unsigned int GLenum_;
typedef unsigned int GLuint_;
typedef int GLint_;
typedef struct GLsync_ *GLsync_;
#define G_BACK 0x0405
#define G_READ_BUFFER 0x0C02
#define G_PACK_ROW_LENGTH 0x0D02
#define G_PACK_SKIP_ROWS 0x0D03
#define G_PACK_SKIP_PIXELS 0x0D04
#define G_PACK_ALIGNMENT 0x0D05
#define G_BGRA 0x80E1
#define G_UNSIGNED_INT_8_8_8_8_REV 0x8367
#define G_STREAM_READ 0x88E1
#define G_PIXEL_PACK_BUFFER 0x88EB
#define G_PIXEL_PACK_BUFFER_BINDING 0x88ED
#define G_READ_FRAMEBUFFER 0x8CA8
#define G_READ_FRAMEBUFFER_BINDING 0x8CAA
#define G_SYNC_GPU_COMMANDS_COMPLETE 0x9117
#define G_ALREADY_SIGNALED 0x911A
#define G_CONDITION_SATISFIED 0x911C
#define G_MAP_READ_BIT 0x0001
#define G_SYNC_FLUSH_COMMANDS_BIT 0x0001

static struct {
	void (*GetIntegerv)(GLenum_, GLint_ *);
	void (*ReadBuffer)(GLenum_);
	void (*ReadPixels)(GLint_, GLint_, int, int, GLenum_, GLenum_, void *);
	void (*PixelStorei)(GLenum_, GLint_);
	GLenum_ (*GetError)(void);
	void (*BindFramebuffer)(GLenum_, GLuint_);
	void (*GenBuffers)(int, GLuint_ *);
	void (*DeleteBuffers)(int, const GLuint_ *);
	void (*BindBuffer)(GLenum_, GLuint_);
	void (*BufferData)(GLenum_, ptrdiff_t, const void *, GLenum_);
	void *(*MapBufferRange)(GLenum_, ptrdiff_t, ptrdiff_t, unsigned int);
	unsigned char (*UnmapBuffer)(GLenum_);
	GLsync_ (*FenceSync)(GLenum_, unsigned int);
	GLenum_ (*ClientWaitSync)(GLsync_, unsigned int, uint64_t);
	void (*DeleteSync)(GLsync_);
} gl;
static GLuint_ g_pbo[2];
static GLsync_ g_fence[2];
static int g_gw, g_gh, g_next, g_checks, g_grab_state;   // g_grab_state: 0 not tried, 1 grabbing, -1 cannot
static uint32_t g_gl_errors;

typedef void *(*gl_loader)(const char *);

static int grab_init(gl_loader load)
{
	const char *missing = NULL;
#define GET(f) do { *(void **)&gl.f = load("gl" #f); if (!gl.f && !missing) missing = "gl" #f; } while (0)
	GET(GetIntegerv); GET(ReadBuffer); GET(ReadPixels); GET(PixelStorei); GET(GetError); GET(BindFramebuffer);
	GET(GenBuffers); GET(DeleteBuffers); GET(BindBuffer); GET(BufferData); GET(MapBufferRange); GET(UnmapBuffer);
	GET(FenceSync); GET(ClientWaitSync); GET(DeleteSync);
#undef GET
	if (missing) logf_("[lcd] no frames: OpenGL has no %s", missing);
	return missing ? -1 : 1;
}

static void grab_resize(int w, int h)
{
	for (int i = 0; i < 2; i++) {
		if (g_fence[i]) gl.DeleteSync(g_fence[i]);
		g_fence[i] = NULL;
	}
	if (g_pbo[0]) gl.DeleteBuffers(2, g_pbo);
	gl.GenBuffers(2, g_pbo);
	for (int i = 0; i < 2; i++) {
		gl.BindBuffer(G_PIXEL_PACK_BUFFER, g_pbo[i]);
		gl.BufferData(G_PIXEL_PACK_BUFFER, (ptrdiff_t)((size_t)w * (size_t)h * 4), NULL, G_STREAM_READ);
	}
	g_gw = w;
	g_gh = h;
	g_next = 0;
}

// the back buffer of the current context's window, w x h, into the block; the game's GL state is kept
static void grab(int w, int h)
{
	if (w <= 0 || h <= 0) return;
	const int first = g_gw == 0;
	GLint_ read_fbo = 0, pack_buf = 0, read_buf = 0, align = 4, row = 0, skip_rows = 0, skip_px = 0;
	gl.GetIntegerv(G_READ_FRAMEBUFFER_BINDING, &read_fbo);
	gl.GetIntegerv(G_PIXEL_PACK_BUFFER_BINDING, &pack_buf);
	gl.GetIntegerv(G_PACK_ALIGNMENT, &align);
	gl.GetIntegerv(G_PACK_ROW_LENGTH, &row);
	gl.GetIntegerv(G_PACK_SKIP_ROWS, &skip_rows);
	gl.GetIntegerv(G_PACK_SKIP_PIXELS, &skip_px);
	gl.BindFramebuffer(G_READ_FRAMEBUFFER, 0);
	gl.GetIntegerv(G_READ_BUFFER, &read_buf);
	gl.ReadBuffer(G_BACK);
	gl.PixelStorei(G_PACK_ALIGNMENT, 4);
	gl.PixelStorei(G_PACK_ROW_LENGTH, 0);
	gl.PixelStorei(G_PACK_SKIP_ROWS, 0);
	gl.PixelStorei(G_PACK_SKIP_PIXELS, 0);

	if (w != g_gw || h != g_gh) grab_resize(w, h);
	// this swap's frame into one buffer...
	const int k = g_next, o = 1 - g_next;
	gl.BindBuffer(G_PIXEL_PACK_BUFFER, g_pbo[k]);
	gl.ReadPixels(0, 0, w, h, G_BGRA, G_UNSIGNED_INT_8_8_8_8_REV, NULL);
	if (g_fence[k]) gl.DeleteSync(g_fence[k]);
	g_fence[k] = gl.FenceSync(G_SYNC_GPU_COMMANDS_COMPLETE, 0);
	// ...and the last swap's out of the other, read by now (a frame's time ago)
	if (g_fence[o]) {
		const GLenum_ r = gl.ClientWaitSync(g_fence[o], G_SYNC_FLUSH_COMMANDS_BIT, 4000000);   // 4 ms at most
		gl.DeleteSync(g_fence[o]);
		g_fence[o] = NULL;
		if (r == G_ALREADY_SIGNALED || r == G_CONDITION_SATISFIED) {
			gl.BindBuffer(G_PIXEL_PACK_BUFFER, g_pbo[o]);
			const size_t bytes = (size_t)w * (size_t)h * 4;
			const void *p = gl.MapBufferRange(G_PIXEL_PACK_BUFFER, 0, (ptrdiff_t)bytes, G_MAP_READ_BIT);
			if (p) {
				int slot = 0;
				uint8_t *dst = block_begin((uint32_t)w, (uint32_t)h, (uint32_t)w * 4, &slot);
				if (dst) {
					memcpy(dst, p, bytes);
					block_commit(slot);
				}
				gl.UnmapBuffer(G_PIXEL_PACK_BUFFER);
			}
		}
	}
	g_next = o;

	gl.BindBuffer(G_PIXEL_PACK_BUFFER, (GLuint_)pack_buf);
	gl.ReadBuffer((GLenum_)read_buf);
	gl.BindFramebuffer(G_READ_FRAMEBUFFER, (GLuint_)read_fbo);
	gl.PixelStorei(G_PACK_ALIGNMENT, align);
	gl.PixelStorei(G_PACK_ROW_LENGTH, row);
	gl.PixelStorei(G_PACK_SKIP_ROWS, skip_rows);
	gl.PixelStorei(G_PACK_SKIP_PIXELS, skip_px);
	// errors only in the first frames, so the game's own are not taken from it later
	if (first || g_checks < 3) {
		g_checks++;
		while (gl.GetError() != 0) g_gl_errors++;
	}
}

static void grab_swap(gl_loader load, int w, int h, const char *api)
{
	if (!g_block || g_grab_state < 0) return;
	if (g_grab_state == 0) g_grab_state = grab_init(load);
	if (g_grab_state < 0) return;
	grab(w, h);
	if (++g_swaps == 1 || g_swaps == 300)
		logf_("[lcd] frame %llu (%s): %dx%d, %u in the block, %u GL errors at the start", (unsigned long long)g_swaps, api, w, h,
			__atomic_load_n(&g_block->frames, __ATOMIC_ACQUIRE), g_gl_errors);
}

// The screen's rate, as the Windows host holds it (spooky_host.cpp, screen_wait): a game that follows its screen
// (Unity's QualitySettings.vSyncCount: a picture at each refresh, or at every 2nd) means the cabinet's, 60 Hz, not the
// user's. The host keeps the number the game gives GLX or EGL, asks them not to wait, and holds the swaps itself.
static int g_screen_hz = 60;   // SPOOKY_HOST_SCREEN_HZ; 0: the user's screen's own
static int g_every;            // a picture every this many refreshes; 0: the game does not follow the screen (atomic)

static void screen_follow(int every)
{
	const int n = every < 0 ? -every : every;   // below 0: the same, but a late picture is not held to the next refresh
	if (__atomic_exchange_n(&g_every, n, __ATOMIC_ACQ_REL) != n && n)
		logf_("[fps] the game follows its screen, a picture every %d refresh%s: %d Hz, the cabinet's", n, n == 1 ? "" : "es", g_screen_hz);
}

// after a swap (the game's render thread): waits for the refresh the picture is due at
static void screen_wait(void)
{
	static long long due;
	const int every = __atomic_load_n(&g_every, __ATOMIC_ACQUIRE);
	const double hz = __atomic_load_n(&g_loading, __ATOMIC_ACQUIRE) ? (double)g_load_fps : every ? (double)g_screen_hz / every : 0;
	if (!every || hz <= 0) { due = 0; return; }
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	const long long now = t.tv_sec * 1000000000LL + t.tv_nsec, one = (long long)(1e9 / hz);
	if (!due || now > due + one) due = now;   // the first, or later than a whole picture: from here on
	else if (now < due) {
		t.tv_sec = (time_t)(due / 1000000000LL);
		t.tv_nsec = (long)(due % 1000000000LL);
		while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL) == EINTR) {}
	}
	due += one;
}

static void (*real_glx_interval_ext)(void *, unsigned long, int);
static int (*real_glx_interval_mesa)(unsigned int);
static unsigned int (*real_egl_interval)(void *, int);
static void h_glx_interval_ext(void *dpy, unsigned long drawable, int every) { screen_follow(every); real_glx_interval_ext(dpy, drawable, 0); }
static int h_glx_interval_mesa(unsigned int every) { screen_follow((int)every); return real_glx_interval_mesa(0); }
static unsigned int h_egl_interval(void *dpy, int every) { screen_follow(every); return real_egl_interval(dpy, 0); }

// GLX
typedef void *(*glx_gpa_fn)(const unsigned char *);
static glx_gpa_fn real_glx_gpa;
static void (*real_glx_swap)(void *, unsigned long);
static void (*real_glx_query_drawable)(void *, unsigned long, int, unsigned int *);
#define GLX_WIDTH_ 0x801D
#define GLX_HEIGHT_ 0x801E

static void *glx_load(const char *name) { return real_glx_gpa ? real_glx_gpa((const unsigned char *)name) : NULL; }

static void h_glx_swap(void *dpy, unsigned long drawable)
{
	if (g_block && g_grab_state >= 0 && real_glx_query_drawable) {
		unsigned int w = 0, h = 0;
		real_glx_query_drawable(dpy, drawable, GLX_WIDTH_, &w);
		real_glx_query_drawable(dpy, drawable, GLX_HEIGHT_, &h);
		grab_swap(glx_load, (int)w, (int)h, "GLX");
	}
	real_glx_swap(dpy, drawable);
	screen_wait();
}

// EGL
typedef void *(*egl_gpa_fn)(const char *);
static egl_gpa_fn real_egl_gpa;
static unsigned int (*real_egl_swap)(void *, void *);
static unsigned int (*real_egl_query_surface)(void *, void *, int, int *);
#define EGL_WIDTH_ 0x3057
#define EGL_HEIGHT_ 0x3056

static void *egl_load(const char *name) { return real_egl_gpa ? real_egl_gpa(name) : NULL; }

static unsigned int h_egl_swap(void *dpy, void *surface)
{
	if (g_block && g_grab_state >= 0 && real_egl_query_surface) {
		int w = 0, h = 0;
		real_egl_query_surface(dpy, surface, EGL_WIDTH_, &w);
		real_egl_query_surface(dpy, surface, EGL_HEIGHT_, &h);
		grab_swap(egl_load, w, h, "EGL");
	}
	const unsigned int ok = real_egl_swap(dpy, surface);
	screen_wait();
	return ok;
}

// another GLX function from where the one just found is: that library, or the stand-in for it (godot_screen.c)
static void *glx_beside(void *handle, const char *name) { return g_screen ? godot_screen_fn(name, NULL) : dlsym(handle, name); }

// the swap functions Unity asks for, by either way of finding them
static void *frame_fn(const char *name, void *real, void *handle)
{
	if (!real || !name || !g_block) return real;
	if (strcmp(name, "glXSwapBuffers") == 0) {
		real_glx_swap = (void (*)(void *, unsigned long))real;
		if (!real_glx_query_drawable) *(void **)&real_glx_query_drawable = handle ? glx_beside(handle, "glXQueryDrawable") : NULL;
		return (void *)h_glx_swap;
	}
	if (strcmp(name, "eglSwapBuffers") == 0) {
		real_egl_swap = (unsigned int (*)(void *, void *))real;
		if (!real_egl_query_surface) *(void **)&real_egl_query_surface = handle ? dlsym(handle, "eglQuerySurface") : NULL;
		return (void *)h_egl_swap;
	}
	if (g_screen_hz > 0) {   // glXSwapIntervalSGI has no "do not wait": left as it is
		if (strcmp(name, "glXSwapIntervalEXT") == 0) { *(void **)&real_glx_interval_ext = real; return (void *)h_glx_interval_ext; }
		if (strcmp(name, "glXSwapIntervalMESA") == 0) { *(void **)&real_glx_interval_mesa = real; return (void *)h_glx_interval_mesa; }
		if (strcmp(name, "eglSwapInterval") == 0) { *(void **)&real_egl_interval = real; return (void *)h_egl_interval; }
	}
	return real;
}

static void *h_glx_gpa(const unsigned char *name)
{
	void *f = real_glx_gpa(name);
	if (name && strcmp((const char *)name, "glXQueryDrawable") == 0 && f && !real_glx_query_drawable) *(void **)&real_glx_query_drawable = f;
	return frame_fn((const char *)name, f, NULL);
}

static void *h_egl_gpa(const char *name)
{
	void *f = real_egl_gpa(name);
	if (name && strcmp(name, "eglQuerySurface") == 0 && f && !real_egl_query_surface) *(void **)&real_egl_query_surface = f;
	return frame_fn(name, f, NULL);
}

// the game's window, parked: X11's types as they lie in memory (Xlib.h's XSetWindowAttributes)
typedef struct {
	unsigned long background_pixmap, background_pixel, border_pixmap, border_pixel;
	int bit_gravity, win_gravity, backing_store;
	unsigned long backing_planes, backing_pixel;
	int save_under;
	long event_mask, do_not_propagate_mask;
	int override_redirect;
	unsigned long colormap, cursor;
} x_set_window_attributes;
#define X_CW_OVERRIDE_REDIRECT (1L << 9)
#define PARK_X (-20000)
#define PARK_Y (-20000)
static int (*real_x_map_raised)(void *, unsigned long);
static int (*real_x_map_window)(void *, unsigned long);
static int (*real_x_move_window)(void *, unsigned long, int, int);
static int (*real_x_move_resize)(void *, unsigned long, int, int, unsigned, unsigned);
static int (*real_x_change_attrs)(void *, unsigned long, unsigned long, x_set_window_attributes *);
static unsigned long (*real_x_intern_atom)(void *, const char *, int);
static int (*real_x_change_property)(void *, unsigned long, unsigned long, unsigned long, int, int, const unsigned char *, int);
static int (*real_x_set_input_focus)(void *, unsigned long, int, unsigned long);
static int (*real_x_get_window_property)(void *, unsigned long, unsigned long, long, long, int, unsigned long,
	unsigned long *, int *, unsigned long *, unsigned long *, unsigned char **);
static int (*real_x_free)(void *);
static unsigned long (*real_x_default_root_window)(void *);
static unsigned long (*real_x_create_window)(void *, unsigned long, int, int, unsigned, unsigned, unsigned, int, unsigned, void *,
	unsigned long, void *);
static int (*real_x_resize)(void *, unsigned long, unsigned, unsigned);
static int (*real_x_send_event)(void *, unsigned long, int, long, void *);
// SPOOKY_HOST_SIZE ("1280x720", with SPOOKY_HOST_PARK): the program's window made and kept that big, out of sight, and
// never full screen, whatever its project asks (Looney Tunes' Godot opens full screen: made the size of the monitor,
// then _NET_WM_STATE_FULLSCREEN asked of the window manager, which Hyprland's XWayland grants even an override-redirect
// window, over the table)
static unsigned g_size_w, g_size_h;
static unsigned long g_made;       // the window made that size; 0: none yet
#define X_XA_ATOM 4UL
#define X_XA_WINDOW 33UL
#define X_XA_WM_HINTS 35UL
#define X_ANY_PROPERTY_TYPE 0UL
#define X_PROP_MODE_REPLACE 0

// one of a window's properties (XGetWindowProperty: Xlib ends the data with a 0 byte); NULL when it has none
static unsigned char *x_property(void *dpy, unsigned long w, unsigned long name, unsigned long type, int *format, unsigned long *n)
{
	unsigned long got_type = 0, after = 0;
	unsigned char *data = NULL;
	*format = 0;
	*n = 0;
	if (real_x_get_window_property(dpy, w, name, 0, 64, 0, type, &got_type, format, n, &after, &data) != 0 || !data) return NULL;
	if (*n == 0) { real_x_free(data); return NULL; }
	return data;
}

// the window manager is Weston's (EWMH: the root's _NET_SUPPORTING_WM_CHECK window is named "Weston WM")
static int wm_is_weston(void *dpy)
{
	if (!real_x_get_window_property || !real_x_free || !real_x_default_root_window || !real_x_intern_atom) return 0;
	const unsigned long check = real_x_intern_atom(dpy, "_NET_SUPPORTING_WM_CHECK", 1);
	const unsigned long name = real_x_intern_atom(dpy, "_NET_WM_NAME", 1);
	if (!check || !name) return 0;
	int format;
	unsigned long n, wm = 0;
	unsigned char *d = x_property(dpy, real_x_default_root_window(dpy), check, X_XA_WINDOW, &format, &n);
	if (d && format == 32) wm = *(unsigned long *)d;   // Xlib gives 32-bit items as longs
	if (d) real_x_free(d);
	if (!wm) return 0;
	d = x_property(dpy, wm, name, X_ANY_PROPERTY_TYPE, &format, &n);
	const int weston = d && format == 8 && strstr((const char *)d, "Weston") != NULL;
	if (d) real_x_free(d);
	return weston;
}

// before the window is first mapped: override-redirect (no window manager takes it), far off every monitor
static void park(void *dpy, unsigned long w)
{
	if (!g_park || g_parked || !real_x_change_attrs || !real_x_move_window) return;
	if (wm_is_weston(dpy)) {
		g_park = 0;
		logf_("[lcd] the window manager is Weston's (WSLg's is): the game's window is shown, not parked (Weston "
			"aborts on a window made override-redirect after it was made)");
		return;
	}
	x_set_window_attributes a;
	memset(&a, 0, sizeof a);
	a.override_redirect = 1;
	real_x_change_attrs(dpy, w, X_CW_OVERRIDE_REDIRECT, &a);
	real_x_move_window(dpy, w, PARK_X, PARK_Y);
	// and never focused: a compositor gives an override-redirect window the keyboard unless it is a kind that takes
	// none (Hyprland: wantsFocus) - a notification, and ICCCM's WM_HINTS with input False
	int unfocused = 0;
	if (real_x_intern_atom && real_x_change_property) {
		const unsigned long type = real_x_intern_atom(dpy, "_NET_WM_WINDOW_TYPE", 0);
		const unsigned long note = real_x_intern_atom(dpy, "_NET_WM_WINDOW_TYPE_NOTIFICATION", 0);
		if (type && note) {
			real_x_change_property(dpy, w, type, X_XA_ATOM, 32, X_PROP_MODE_REPLACE, (const unsigned char *)&note, 1);
			unfocused = 1;
		}
		// XWMHints as it goes on the wire: flags (InputHint), input False, then seven fields unused
		long hints[9] = { 1L, 0 };
		real_x_change_property(dpy, w, X_XA_WM_HINTS, X_XA_WM_HINTS, 32, X_PROP_MODE_REPLACE, (const unsigned char *)hints, 9);
	}
	g_parked = w;
	logf_("[lcd] the game's window (0x%lx) parked at %d,%d, override-redirect%s", w, PARK_X, PARK_Y,
		unfocused ? ", a notification that takes no input" : " (no atoms: it may take the keyboard)");
}

// the game asking for the keyboard for its parked window: not given
static int h_x_set_input_focus(void *dpy, unsigned long w, int revert, unsigned long t)
{
	if (g_parked && w == g_parked) return 1;
	return real_x_set_input_focus(dpy, w, revert, t);
}

static int h_x_map_raised(void *dpy, unsigned long w) { park(dpy, w); return real_x_map_raised(dpy, w); }
static int h_x_map_window(void *dpy, unsigned long w) { park(dpy, w); return real_x_map_window(dpy, w); }
static int h_x_move_window(void *dpy, unsigned long w, int x, int y)
{
	if (g_parked && w == g_parked) { x = PARK_X; y = PARK_Y; }
	return real_x_move_window(dpy, w, x, y);
}
static int h_x_move_resize(void *dpy, unsigned long w, int x, int y, unsigned width, unsigned height)
{
	if (g_parked && w == g_parked) { x = PARK_X; y = PARK_Y; }
	if (g_made && w == g_made) { width = g_size_w; height = g_size_h; }
	return real_x_move_resize(dpy, w, x, y, width, height);
}
static int h_x_resize(void *dpy, unsigned long w, unsigned width, unsigned height)
{
	if (g_made && w == g_made) { width = g_size_w; height = g_size_h; }
	return real_x_resize(dpy, w, width, height);
}

// the program's first window of the root that draws (InputOutput, 1): made SPOOKY_HOST_SIZE big, out of sight
static unsigned long h_x_create_window(void *dpy, unsigned long parent, int x, int y, unsigned width, unsigned height, unsigned border,
	int depth, unsigned cls, void *visual, unsigned long mask, void *attrs)
{
	const int mine = g_size_w && !g_made && cls == 1 && width >= 64 && height >= 64
		&& (!real_x_default_root_window || parent == real_x_default_root_window(dpy));
	if (mine) {
		logf_("[lcd] the program's window, asked %ux%u at %d,%d, made %ux%u out of sight", width, height, x, y, g_size_w, g_size_h);
		x = PARK_X;
		y = PARK_Y;
		width = g_size_w;
		height = g_size_h;
	}
	const unsigned long w = real_x_create_window(dpy, parent, x, y, width, height, border, depth, cls, visual, mask, attrs);
	if (mine && w) g_made = w;
	return w;
}

// XClientMessageEvent as Xlib lays it out (LP64): type, serial, send_event, display, window, message_type, format, data
struct x_client_message { int type; unsigned long serial; int send_event; void *display; unsigned long window, message_type; int format; long l[5]; };
#define X_CLIENT_MESSAGE 33
// the program asking the window manager to make its window full screen (_NET_WM_STATE): not asked
static int h_x_send_event(void *dpy, unsigned long to, int propagate, long mask, void *event)
{
	const struct x_client_message *m = (const struct x_client_message *)event;
	if (g_made && m && m->type == X_CLIENT_MESSAGE && m->window == g_made && real_x_intern_atom
		&& m->message_type == real_x_intern_atom(dpy, "_NET_WM_STATE", 1)) {
		logf_("[lcd] the program's _NET_WM_STATE (%ld) for its window: not sent, the window stays out of sight", m->l[0]);
		return 1;
	}
	return real_x_send_event(dpy, to, propagate, mask, event);
}

static void *window_fn(const char *name, void *real, void *handle)
{
	if (!real || !name || !g_park) return real;
	if (!real_x_change_attrs && handle) *(void **)&real_x_change_attrs = dlsym(handle, "XChangeWindowAttributes");
	if (!real_x_move_window && handle) *(void **)&real_x_move_window = dlsym(handle, "XMoveWindow");
	if (!real_x_intern_atom && handle) *(void **)&real_x_intern_atom = dlsym(handle, "XInternAtom");
	if (!real_x_change_property && handle) *(void **)&real_x_change_property = dlsym(handle, "XChangeProperty");
	if (!real_x_get_window_property && handle) *(void **)&real_x_get_window_property = dlsym(handle, "XGetWindowProperty");
	if (!real_x_free && handle) *(void **)&real_x_free = dlsym(handle, "XFree");
	if (!real_x_default_root_window && handle) *(void **)&real_x_default_root_window = dlsym(handle, "XDefaultRootWindow");
	if (strcmp(name, "XSetInputFocus") == 0) { real_x_set_input_focus = (int (*)(void *, unsigned long, int, unsigned long))real; return (void *)h_x_set_input_focus; }
	if (strcmp(name, "XMapRaised") == 0) { real_x_map_raised = (int (*)(void *, unsigned long))real; return (void *)h_x_map_raised; }
	if (strcmp(name, "XMapWindow") == 0) { real_x_map_window = (int (*)(void *, unsigned long))real; return (void *)h_x_map_window; }
	if (strcmp(name, "XMoveWindow") == 0) { real_x_move_window = (int (*)(void *, unsigned long, int, int))real; return (void *)h_x_move_window; }
	if (strcmp(name, "XMoveResizeWindow") == 0) { real_x_move_resize = (int (*)(void *, unsigned long, int, int, unsigned, unsigned))real; return (void *)h_x_move_resize; }
	if (g_size_w && strcmp(name, "XCreateWindow") == 0) { *(void **)&real_x_create_window = real; return (void *)h_x_create_window; }
	if (g_size_w && strcmp(name, "XResizeWindow") == 0) { *(void **)&real_x_resize = real; return (void *)h_x_resize; }
	if (g_size_w && strcmp(name, "XSendEvent") == 0) { *(void **)&real_x_send_event = real; return (void *)h_x_send_event; }
	return real;
}

static void point_mono_dlsym(void);

// UnityPlayer.so's dlsym. Unity asks with Mono's handle (an RTLD_NEXT from it would be answered as from this library)
static void *unity_dlsym(void *handle, const char *name)
{
	void *f = dlsym(handle, name);
	if (f && name && g_root[0] && strncmp(name, "mono_", 5) == 0) {
		static pthread_once_t once = PTHREAD_ONCE_INIT;
		pthread_once(&once, point_mono_dlsym);   // Mono is in, and has run nothing of the game's yet
	}
	if (f && name && strcmp(name, "mono_add_internal_call") == 0) {
		real_add_icall = (add_icall_fn)f;
		g_mono = handle;
		return (void *)h_add_icall;
	}
	if (name && g_screen) {
		void *const ours = godot_screen_fn(name, f);
		// Unity's GLX is the stand-in's alone, and goes on to the hooks below: its swap is where the frames are read
		if (g_block && strncmp(name, "glX", 3) == 0) f = ours;
		else if (ours) return ours;
	}
	if (f && name && g_block) {
		if (strcmp(name, "glXGetProcAddressARB") == 0 || strcmp(name, "glXGetProcAddress") == 0) {
			real_glx_gpa = (glx_gpa_fn)f;
			return (void *)h_glx_gpa;
		}
		if (strcmp(name, "eglGetProcAddress") == 0) {
			real_egl_gpa = (egl_gpa_fn)f;
			return (void *)h_egl_gpa;
		}
		if (name[0] == 'g' || name[0] == 'e') {
			if (strcmp(name, "glXQueryDrawable") == 0 && !real_glx_query_drawable) *(void **)&real_glx_query_drawable = f;
			if (strcmp(name, "eglQuerySurface") == 0 && !real_egl_query_surface) *(void **)&real_egl_query_surface = f;
			// a swap found here before the loader: the loader too, from the same library
			if (strcmp(name, "glXSwapBuffers") == 0 && !real_glx_gpa) real_glx_gpa = (glx_gpa_fn)glx_beside(handle, "glXGetProcAddressARB");
			if (strcmp(name, "eglSwapBuffers") == 0 && !real_egl_gpa) real_egl_gpa = (egl_gpa_fn)dlsym(handle, "eglGetProcAddress");
			return frame_fn(name, f, handle);
		}
	}
	if (f && name && g_park && name[0] == 'X') return window_fn(name, f, handle);
	return f;
}

// Mono's dlsym: a function of the C library that this library has its own of is this library's
static void *mono_dlsym(void *handle, const char *name)
{
	void *const f = dlsym(handle, name);
	if (!f || !name || f != dlsym(RTLD_NEXT, name)) return f;
	void *const first = dlsym(RTLD_DEFAULT, name);
	Dl_info ours, its;
	if (!first || first == f || !dladdr((void *)mono_dlsym, &ours) || !dladdr(first, &its) || its.dli_fbase != ours.dli_fbase) return f;
	logf_("the game's code calls the C library's %s: the host's", name);
	return first;
}

#if defined(__x86_64__)
#define SLOT_RELOC(t) ((t) == R_X86_64_JUMP_SLOT || (t) == R_X86_64_GLOB_DAT)
#elif defined(__aarch64__)
#define SLOT_RELOC(t) ((t) == R_AARCH64_JUMP_SLOT || (t) == R_AARCH64_GLOB_DAT)
#else
#define SLOT_RELOC(t) 0
#endif

// a module whose references to dlsym (its GOT) are pointed at one of ours: Unity's player, UnityPlayer.so, or for a game on
// Godot the program itself, which the loader names "" (unity_dlsym); Mono (mono_dlsym)
struct dlsym_user { const char *module; void *to; int places; };

// that done to it; how many places in the struct dlsym_user that data is
static int point_dlsym(struct dl_phdr_info *info, size_t size, void *data)
{
	struct dlsym_user *const user = data;
	const char *const path = info->dlpi_name, *const slash = path ? strrchr(path, '/') : NULL;
	(void)size;
	if (!path || strcmp(slash ? slash + 1 : path, user->module) != 0) return 0;
	const ElfW(Addr) base = info->dlpi_addr;
	const ElfW(Dyn) *dyn = NULL;
	ElfW(Addr) relro = 0, relro_end = 0;
	for (int i = 0; i < info->dlpi_phnum; i++) {
		const ElfW(Phdr) *ph = &info->dlpi_phdr[i];
		if (ph->p_type == PT_DYNAMIC) dyn = (const ElfW(Dyn) *)(base + ph->p_vaddr);
		if (ph->p_type == PT_GNU_RELRO) { relro = base + ph->p_vaddr; relro_end = relro + ph->p_memsz; }
	}
	if (!dyn) return 1;
	const ElfW(Sym) *syms = NULL;
	const char *strs = NULL;
	const ElfW(Rela) *tables[2] = { NULL, NULL };
	size_t sizes[2] = { 0, 0 };
	// the loader has usually moved these to where the library lies; one that is below it has not been
#define AT(p) ((p) < base ? base + (p) : (p))
	for (const ElfW(Dyn) *d = dyn; d->d_tag != DT_NULL; d++)
		switch (d->d_tag) {
		case DT_SYMTAB: syms = (const ElfW(Sym) *)AT(d->d_un.d_ptr); break;
		case DT_STRTAB: strs = (const char *)AT(d->d_un.d_ptr); break;
		case DT_JMPREL: tables[0] = (const ElfW(Rela) *)AT(d->d_un.d_ptr); break;
		case DT_PLTRELSZ: sizes[0] = d->d_un.d_val; break;
		case DT_RELA: tables[1] = (const ElfW(Rela) *)AT(d->d_un.d_ptr); break;
		case DT_RELASZ: sizes[1] = d->d_un.d_val; break;
		}
#undef AT
	if (!syms || !strs) return 1;
	const long page = sysconf(_SC_PAGESIZE);
	for (int t = 0; t < 2; t++)
		for (size_t i = 0; tables[t] && i < sizes[t] / sizeof(ElfW(Rela)); i++) {
			const ElfW(Rela) *r = &tables[t][i];
			if (!SLOT_RELOC(ELF64_R_TYPE(r->r_info)) || strcmp(strs + syms[ELF64_R_SYM(r->r_info)].st_name, "dlsym") != 0) continue;
			void **slot = (void **)(base + r->r_offset);
			void *const at = (void *)((uintptr_t)slot & ~(uintptr_t)(page - 1));
			const int ro = (ElfW(Addr))slot >= relro && (ElfW(Addr))slot < relro_end;
			if (mprotect(at, (size_t)page, PROT_READ | PROT_WRITE) != 0) { logf_("%s's dlsym: not writable (%d)", user->module, errno); continue; }
			*slot = user->to;
			if (ro) mprotect(at, (size_t)page, PROT_READ);
			user->places++;
		}
	return 1;
}

static void point_mono_dlsym(void)
{
	struct dlsym_user mono = { "libmonobdwgc-2.0.so", (void *)mono_dlsym, 0 };
	dl_iterate_phdr(point_dlsym, &mono);
	if (!mono.places) logf_("no %s with a dlsym: a file the game's code names to the C library itself is not found below /game", mono.module);
}

// a child the game forks starts with our locks free, whatever another thread held at the fork
static void after_fork_child(void)
{
	pthread_mutex_init(&g_ports_mu, NULL);
	pthread_mutex_init(&g_log_mu, NULL);
}

__attribute__((constructor)) static void spooky_host_init(void)
{
	clock_gettime(CLOCK_MONOTONIC, &g_t0);
	g_game_pid = getpid();
	(void)REAL(write);
	pthread_atfork(NULL, NULL, after_fork_child);
	const char *root = getenv("SPOOKY_HOST_GAME_ROOT"), *code = getenv("SPOOKY_HOST_CODE");
	if (root) snprintf(g_root, sizeof g_root, "%s", root);
	if (code) snprintf(g_code, sizeof g_code, "%s", code);
	while (g_root[0] && g_root[strlen(g_root) - 1] == '/') g_root[strlen(g_root) - 1] = '\0';
	while (g_code[0] && g_code[strlen(g_code) - 1] == '/') g_code[strlen(g_code) - 1] = '\0';
	const char *writes = getenv("SPOOKY_HOST_CODE_WRITES"), *shell = getenv("SPOOKY_HOST_SHELL");
	if (writes) snprintf(g_code_writes, sizeof g_code_writes, "%s", writes);
	if (shell) snprintf(g_shell, sizeof g_shell, "%s", shell);
	const char *trace = getenv("SPOOKY_HOST_TRACE");
	g_trace = trace && trace[0] == '1';
	const char *log = getenv("SPOOKY_HOST_LOG");
	if (log && *log) g_log = REAL(open)(log, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	parse_links(getenv("SPOOKY_HOST_LINKS"));
	open_block(getenv("SPOOKY_HOST_FRAMES"));
	const char *show = getenv("SPOOKY_HOST_WINDOW"), *park = getenv("SPOOKY_HOST_PARK");
	g_park_only = !g_block && park && strcmp(park, "1") == 0;
	g_screen = !g_park_only && godot_screen_init(getenv("SPOOKY_HOST_SCREEN"), logf_);
	unsetenv("SPOOKY_HOST_SCREEN");   // the engine's own, not for the programs the game starts
	g_park = !g_screen && (g_block || g_park_only) && !(show && strcmp(show, "show") == 0);
	const char *size = getenv("SPOOKY_HOST_SIZE");
	unsigned sw = 0, sh = 0;
	if (g_park_only && g_park && size && sscanf(size, "%ux%u", &sw, &sh) == 2 && sw >= 64 && sh >= 64 && sw <= 16384 && sh <= 16384) {
		g_size_w = sw;
		g_size_h = sh;
	}
	const char *loaded = getenv("SPOOKY_HOST_LOADED"), *rate = getenv("SPOOKY_HOST_LOAD_FPS");
	if (rate && *rate) g_load_fps = atoi(rate);
	const char *hz = getenv("SPOOKY_HOST_SCREEN_HZ");
	if (hz && *hz) g_screen_hz = atoi(hz);
	const int load_rate = loaded && *loaded && g_load_fps != 0;
	// Unity's frames go into a block of ours; a Godot game, which has none here, is the program itself
	struct dlsym_user player = { g_park_only || (g_screen && !g_block) ? "" : "UnityPlayer.so", (void *)unity_dlsym, 0 };
	if (load_rate || g_block || (g_park_only && g_park) || g_screen || g_root[0]) dl_iterate_phdr(point_dlsym, &player);
	const int places = player.places;
	if (load_rate) {
		snprintf(g_load_end, sizeof g_load_end, "%s", loaded);
		__atomic_store_n(&g_loading, places > 0, __ATOMIC_RELEASE);
		logf_(places ? "[fps] Unity's player finds Mono through the host (%d place(s)): the loading rate until the game's line"
			: "[fps] no UnityPlayer.so with a dlsym (%d): the game's own rate", places);
	}
	if (g_park_only || (g_screen && !g_block)) setvbuf(stdout, NULL, _IOLBF, 0);   // what Godot says, in its log as it says it
	if (g_screen && !places) {
		logf_("[screen] the program has no dlsym to point here");
		fprintf(stderr, "vpmu: this game does not take a screen without a window\n");
		_exit(1);
	}
	if (g_park_only)
		logf_(!g_park ? "[lcd] the program's window stays in sight (%d)"
			: places ? "[lcd] the program's window is parked (its dlsym is the host's in %d place(s))"
			: "[lcd] the program has no dlsym to point here (%d): its window is NOT parked", places);
	if (g_block)
		logf_(places ? "[lcd] frames into the block (%u bytes a slot), the window %s; Unity's dlsym is the host's"
			: "[lcd] no UnityPlayer.so with a dlsym: no frames (%u bytes a slot, window %s)", g_block->slot_bytes, g_screen ? "on no screen" : g_park ? "parked" : "shown");
	logf_("libspooky_host: /game = %s%s%s; %d link(s)", g_root[0] ? g_root : "(not mapped)", g_code[0] ? ", /game/code = " : "", g_code, g_link_count);
	const char *life = getenv("SPOOKY_HOST_LIFELINE");
	if (life && *life) {
		const int fd = atoi(life);
		unsetenv("SPOOKY_HOST_LIFELINE");   // the game's own: what it forks does not hold the machine
		fcntl(fd, F_SETFD, FD_CLOEXEC);
		pthread_t th;
		if (fcntl(fd, F_GETFD) >= 0 && pthread_create(&th, NULL, lifeline_thread, (void *)(intptr_t)fd) == 0) pthread_detach(th);
		else logf_("no lifeline (fd %d): the game may outlive the machine", fd);
	}
}
