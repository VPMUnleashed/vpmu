// license:BSD-3-Clause

// VPMU's stand-in for libftdi1, off Windows: one FTDI device, the P-ROC VPMU models, for the game's own libpinproc
// (built with it into pinproc.so). The same device as VPMU's ftd2xx.dll on Windows (ftd2xx_vpmu.cpp):
//
// The device is there when VPMU started the game: VPMU_PROC_LINK=tcp:127.0.0.1:<port>#<token> in the
// environment. Opening it connects to VPMU and sends the token as the first line; after that the link carries
// the board's bytes as they are, both ways. Without VPMU_PROC_LINK there is no device, so P-ROC software reports
// the board missing, as it would with none plugged in. VPMU_PROC_LINK_LOG=<file> logs each open and close and
// the byte counts.
//
// Pacing, as ftd2xx.dll's: the USB link holds the game's loop back on the machine, so the first write after a read (a
// pass of the loop) starts at least VPMU_PROC_LINK_PACE_US microseconds (default 1000, 0 for none) after the last
// such write. The writes that follow it with no read between are one burst and go at once, as the bus carries them:
// a light show writes each of its LEDs' channels on its own.
//
// Answers: the board answers a request at once, VPMU when the machine next runs a frame. P-ROC software gives an answer
// about 100 ms, then asks again, and the late one is taken for another request's: the game ends. So a read waits for an
// answer that is still due, up to k_answer_wait_ms, as long as a hitch of the table may last.

#include "libftdi1/ftdi.h"

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#ifdef MSG_NOSIGNAL
#define VPMU_SEND_FLAGS MSG_NOSIGNAL
#else
#define VPMU_SEND_FLAGS 0
#endif

namespace {

const char *const k_manufacturer = "VPMU";
const char *const k_description = "VPMU P-ROC";
const char *const k_serial = "VPMU0001";
const int k_vendor = 0x0403, k_product = 0x6001;   // FTDI's FT245R, the P-ROC's chip

struct link_address {
	std::string host, port, token;
};

bool parse_link(link_address &a)
{
	const char *v = getenv("VPMU_PROC_LINK");
	if (!v || strncmp(v, "tcp:", 4) != 0) return false;
	std::string s(v + 4);
	const size_t hash = s.find('#'), colon = s.rfind(':', hash);
	if (hash == std::string::npos || colon == std::string::npos) return false;
	a.host = s.substr(0, colon);
	a.port = s.substr(colon + 1, hash - colon - 1);
	a.token = s.substr(hash + 1);
	return !a.host.empty() && !a.port.empty();
}

std::mutex g_log_mu;
FILE *g_log = nullptr;
void logf(const char *fmt, ...)
{
	std::lock_guard<std::mutex> lk(g_log_mu);
	static bool tried = false;
	if (!tried) {
		tried = true;
		if (const char *p = getenv("VPMU_PROC_LINK_LOG")) g_log = fopen(p, "a");
	}
	if (!g_log) return;
	va_list ap;
	va_start(ap, fmt);
	vfprintf(g_log, fmt, ap);
	va_end(ap);
	fputc('\n', g_log);
	fflush(g_log);
}

thread_local std::string t_error;
int fail(int code, const std::string &why)
{
	t_error = why;
	return code;
}

constexpr int k_answer_wait_ms = 500;

// the words that go by, one way: a header, then as many words of data as it says (proc_board.cpp's header() and event())
struct word_stream {
	uint32_t word = 0, data = 0;   // the word that is coming in; the data still to come
	unsigned bytes = 0;            // the bytes of it that are here
	bool counts = false;           // what the data belongs to is counted at its end
};

struct device {
	int s = -1;
	std::mutex mu;
	std::vector<uint8_t> rx;   // received, not yet read
	uint64_t in = 0, out = 0, paced = 0, burst = 0;
	int64_t pace_ns = 0, last_write = 0;
	std::atomic<bool> read_since_write { true };   // the next write starts a pass, and is paced
	word_stream to_board, to_game;
	uint64_t asked = 0, answered = 0;   // the requests, and the answers that are here whole
	uint64_t waits = 0;                 // reads that waited for an answer longer than 100 ms
};

int64_t now_ns()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
}

void pace_setup(device *d)
{
	long us = 1000;
	if (const char *v = getenv("VPMU_PROC_LINK_PACE_US")) us = strtol(v, nullptr, 10);
	if (us <= 0) return;
	d->pace_ns = int64_t(us) * 1000;
	logf("pacing: a write at most every %ld us", us);
}

void pace_wait(device *d)
{
	if (!d->pace_ns) return;
	if (!d->read_since_write.exchange(false)) {   // one of the burst that a pass's first write began
		d->burst++;
		return;
	}
	const int64_t due = d->last_write + d->pace_ns;
	int64_t now = now_ns();
	if (d->last_write && now < due) {
		d->paced++;
#ifdef __APPLE__
		// macOS has no clock_nanosleep/TIMER_ABSTIME. Recalculate the
		// relative delay against the monotonic deadline after interruptions.
		while (now < due) {
			const int64_t left = due - now;
			const timespec t { time_t(left / 1000000000), long(left % 1000000000) };
			if (nanosleep(&t, nullptr) != 0 && errno != EINTR) break;
			now = now_ns();
		}
#else
		timespec t;
		t.tv_sec = time_t(due / 1000000000);
		t.tv_nsec = long(due % 1000000000);
		while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, nullptr) == EINTR) {}
#endif
		now = now_ns();
	}
	d->last_write = now;
}

// the requests among the bytes to the board, and the answers among those from it. A header's top bit: a write to the
// board, an event from it; else it is a request, or its answer
void count_words(word_stream &w, const uint8_t *p, size_t n, bool from_board, uint64_t &count)
{
	for (size_t i = 0; i < n; i++) {
		w.word = w.word << 8 | p[i];
		if (++w.bytes < 4) continue;
		w.bytes = 0;
		if (w.data) {
			if (!--w.data && w.counts) count++;
			continue;
		}
		const uint32_t length = (w.word >> 20) & 0x7ff;
		const bool other = w.word >> 31;
		if (!other && !(from_board && length)) count++;   // a request is whole with its header, an answer with its data
		w.counts = from_board && !other;
		w.data = from_board || other ? length : 0;
	}
}

// what is waiting on the socket, into rx; false when the link is gone
bool pull(device *d)
{
	for (;;) {
		int n = 0;
		if (ioctl(d->s, FIONREAD, &n) != 0) return false;
		if (n == 0) {
			// a closed link reads as ready with nothing to read
			fd_set rd;
			FD_ZERO(&rd);
			FD_SET(d->s, &rd);
			timeval tv { 0, 0 };
			if (select(d->s + 1, &rd, nullptr, nullptr, &tv) > 0) {
				char c;
				if (recv(d->s, &c, 1, MSG_PEEK) <= 0) return false;
				continue;
			}
			return true;
		}
		const size_t at = d->rx.size();
		d->rx.resize(at + size_t(n));
		const ssize_t got = recv(d->s, d->rx.data() + at, size_t(n), 0);
		if (got <= 0) { d->rx.resize(at); return false; }
		d->rx.resize(at + size_t(got));
		d->in += uint64_t(got);
		count_words(d->to_game, d->rx.data() + at, size_t(got), true, d->answered);
	}
}

device *as_device(ftdi_context *c) { return c ? static_cast<device *>(c->vpmu) : nullptr; }

} // namespace

extern "C" {

int ftdi_init(ftdi_context *ftdi)
{
	if (!ftdi) return fail(-1, "no context");
	ftdi->type = TYPE_R;
	ftdi->vpmu = nullptr;
	return 0;
}

void ftdi_deinit(ftdi_context *ftdi)
{
	if (as_device(ftdi)) ftdi_usb_close(ftdi);
}

int ftdi_usb_find_all(ftdi_context *, ftdi_device_list **devlist, int vendor, int product)
{
	if (!devlist) return fail(-1, "no list");
	*devlist = nullptr;
	link_address a;
	if (vendor != k_vendor || product != k_product || !parse_link(a)) return 0;
	*devlist = new ftdi_device_list { nullptr, nullptr };
	return 1;
}

void ftdi_list_free(ftdi_device_list **devlist)
{
	if (!devlist) return;
	for (ftdi_device_list *d = *devlist; d;) {
		ftdi_device_list *next = d->next;
		delete d;
		d = next;
	}
	*devlist = nullptr;
}

int ftdi_usb_get_strings(ftdi_context *, libusb_device *, char *manufacturer, int mnf_len, char *description, int desc_len,
	char *serial, int serial_len)
{
	if (manufacturer && mnf_len > 0) snprintf(manufacturer, size_t(mnf_len), "%s", k_manufacturer);
	if (description && desc_len > 0) snprintf(description, size_t(desc_len), "%s", k_description);
	if (serial && serial_len > 0) snprintf(serial, size_t(serial_len), "%s", k_serial);
	return 0;
}

int ftdi_usb_open(ftdi_context *ftdi, int vendor, int product)
{
	if (!ftdi) return fail(-1, "no context");
	link_address a;
	if (vendor != k_vendor || product != k_product || !parse_link(a)) return fail(-3, "device not found");
	addrinfo hints {}, *res = nullptr;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(a.host.c_str(), a.port.c_str(), &hints, &res) != 0 || !res) return fail(-3, "device not found");
	const int s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
	const bool up = s >= 0 && connect(s, res->ai_addr, res->ai_addrlen) == 0;
	freeaddrinfo(res);
	if (!up) {
		if (s >= 0) close(s);
		logf("ftdi_usb_open: VPMU does not answer on %s:%s", a.host.c_str(), a.port.c_str());
		return fail(-8, "VPMU does not answer");
	}
	int one = 1;
	setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
#ifdef SO_NOSIGPIPE
	setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
	const std::string hello = a.token + "\n";
	if (send(s, hello.c_str(), hello.size(), VPMU_SEND_FLAGS) != ssize_t(hello.size())) {
		close(s);
		return fail(-8, "the link closed");
	}
	device *d = new device;
	d->s = s;
	pace_setup(d);
	ftdi->vpmu = d;
	logf("ftdi_usb_open: linked to %s:%s", a.host.c_str(), a.port.c_str());
	return 0;
}

int ftdi_usb_close(ftdi_context *ftdi)
{
	device *d = as_device(ftdi);
	if (!d) return 0;
	logf("ftdi_usb_close: %llu bytes in, %llu out, %llu writes paced, %llu in bursts; %llu requests, %llu answered, %llu late",
		(unsigned long long)d->in, (unsigned long long)d->out, (unsigned long long)d->paced, (unsigned long long)d->burst,
		(unsigned long long)d->asked, (unsigned long long)d->answered, (unsigned long long)d->waits);
	close(d->s);
	delete d;
	ftdi->vpmu = nullptr;
	return 0;
}

int ftdi_read_chipid(ftdi_context *ftdi, unsigned int *chipid)
{
	if (!as_device(ftdi) || !chipid) return fail(-1, "device not open");
	*chipid = 0x56504d55;   // "VPMU": no real chip's ID
	return 0;
}

int ftdi_read_data_set_chunksize(ftdi_context *ftdi, unsigned int) { return as_device(ftdi) ? 0 : fail(-1, "device not open"); }
int ftdi_set_latency_timer(ftdi_context *ftdi, unsigned char) { return as_device(ftdi) ? 0 : fail(-1, "device not open"); }

// libftdi's read returns what is there, up to size; P-ROC software polls it. This waits only when there is none: a
// moment, or for the answer that is due
int ftdi_read_data(ftdi_context *ftdi, unsigned char *buf, int size)
{
	device *d = as_device(ftdi);
	if (!d || !buf || size < 0) return fail(-666, "device not open");
	d->read_since_write = true;
	std::lock_guard<std::mutex> lk(d->mu);
	bool alive = pull(d);
	if (alive && d->rx.empty() && size) {
		fd_set rd;
		FD_ZERO(&rd);
		FD_SET(d->s, &rd);
		const bool due = d->asked > d->answered;
		timeval tv { 0, due ? k_answer_wait_ms * 1000 : 2000 };
		const int64_t from = now_ns();
		if (select(d->s + 1, &rd, nullptr, nullptr, &tv) > 0) alive = pull(d);
		if (due && now_ns() - from > 100 * 1000000) {
			d->waits++;
			logf("ftdi_read_data: waited %lld ms for an answer", (long long)((now_ns() - from) / 1000000));
		}
	}
	const size_t n = d->rx.size() < size_t(size) ? d->rx.size() : size_t(size);
	memcpy(buf, d->rx.data(), n);
	d->rx.erase(d->rx.begin(), d->rx.begin() + std::ptrdiff_t(n));
	if (!alive && !n) return fail(-1, "the link closed");
	return int(n);
}

int ftdi_write_data(ftdi_context *ftdi, const unsigned char *buf, int size)
{
	device *d = as_device(ftdi);
	if (!d || !buf || size < 0) return fail(-666, "device not open");
	pace_wait(d);
	int done = 0;
	while (done < size) {
		const ssize_t n = send(d->s, buf + done, size_t(size - done), VPMU_SEND_FLAGS);
		if (n <= 0) break;
		done += int(n);
	}
	{
		std::lock_guard<std::mutex> lk(d->mu);
		d->out += uint64_t(done);
		count_words(d->to_board, buf, size_t(done), false, d->asked);
	}
	if (done != size) return done ? done : fail(-1, "the link closed");
	return done;
}

const char *ftdi_get_error_string(ftdi_context *)
{
	return t_error.c_str();
}

} // extern "C"
